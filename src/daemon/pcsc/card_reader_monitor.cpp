/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "card_reader_monitor.h"
#include "../logging_categories.h"
#include <QDebug>
#include <QMutexLocker>
#include <QStringList>
#include <vector>
#include <cstring>

namespace YubiKeyOath {
namespace Daemon {

// PC/SC state flags
#ifndef SCARD_STATE_UNAWARE
#define SCARD_STATE_UNAWARE 0x00000000
#endif
#ifndef SCARD_STATE_CHANGED
#define SCARD_STATE_CHANGED 0x00000002
#endif
#ifndef SCARD_STATE_PRESENT
#define SCARD_STATE_PRESENT 0x00000020
#endif
#ifndef SCARD_STATE_EMPTY
#define SCARD_STATE_EMPTY 0x00000010
#endif

// PC/SC error codes
#ifndef SCARD_E_UNKNOWN_READER
#define SCARD_E_UNKNOWN_READER ((LONG)0x80100009)
#endif
#ifndef SCARD_E_NO_SERVICE
#define SCARD_E_NO_SERVICE ((LONG)0x8010001D)
#endif
#ifndef SCARD_E_SERVICE_STOPPED
#define SCARD_E_SERVICE_STOPPED ((LONG)0x8010001E)
#endif
#ifndef SCARD_E_INVALID_HANDLE
#define SCARD_E_INVALID_HANDLE ((LONG)0x80100003)
#endif

CardReaderMonitor::CardReaderMonitor(QObject *parent)
    : QThread(parent)
{
    qCDebug(CardReaderMonitorLog) << "Constructor called";
}

CardReaderMonitor::~CardReaderMonitor()
{
    qCDebug(CardReaderMonitorLog) << "Destructor called";
    stopMonitoring();
}

void CardReaderMonitor::startMonitoring(SCARDCONTEXT context)
{
    qCDebug(CardReaderMonitorLog) << "startMonitoring() called";

    QMutexLocker locker(&m_mutex);  // NOLINT(misc-const-correctness) - QMutexLocker destructor unlocks

    if (m_running) {
        qCDebug(CardReaderMonitorLog) << "Already running";
        return;
    }

    m_context = context;
    m_running = true;

    qCDebug(CardReaderMonitorLog) << "Starting thread";
    start();
}

void CardReaderMonitor::stopMonitoring()
{
    qCDebug(CardReaderMonitorLog) << "stopMonitoring() called";

    if (!m_running) {
        qCDebug(CardReaderMonitorLog) << "Not running";
        return;
    }

    m_running = false;

    // Cancel blocking SCardGetStatusChange()
    if (m_context) {
        qCDebug(CardReaderMonitorLog) << "Calling SCardCancel() to interrupt blocking call";
        SCardCancel(m_context);
    }

    // Wait for thread to finish
    if (isRunning()) {
        qCDebug(CardReaderMonitorLog) << "Waiting for thread to finish";
        wait(5000); // 5 second timeout
    }

    qCDebug(CardReaderMonitorLog) << "Stopped";
}

void CardReaderMonitor::run()
{
    qCDebug(CardReaderMonitorLog) << "Thread started";

    while (m_running) {
        // Monitor for reader changes (PnP) - detects USB YubiKey plug/unplug
        if (!monitorReaderChanges()) {
            break; // Error or cancelled
        }

        // Also monitor all existing readers for card insertion/removal
        // This is needed for NFC readers where YubiKey appears as a card
        if (!monitorAllReadersForCardChanges()) {
            break; // Error or cancelled
        }
    }

    qCDebug(CardReaderMonitorLog) << "Thread finished";
}

bool CardReaderMonitor::monitorReaderChanges()
{
    if (!m_running || !m_context) {
        return false;
    }

    SCARD_READERSTATE readerState;
    memset(&readerState, 0, sizeof(readerState));

    readerState.szReader = PNP_NOTIFICATION;
    readerState.dwCurrentState = m_lastPnPState;

    qCDebug(CardReaderMonitorLog) << "Monitoring for reader changes (PnP)";

    // Wait for reader change with 1 second timeout
    // (short timeout so we can check m_running frequently)
    const LONG result = SCardGetStatusChange(m_context, 1000, &readerState, 1);

    if (result == SCARD_E_TIMEOUT) {
        // Timeout is normal - no changes detected
        return true;
    }

    if (result == SCARD_E_CANCELLED) {
        qCDebug(CardReaderMonitorLog) << "SCardGetStatusChange cancelled (reader changes)";
        return false;
    }

    if (result != SCARD_S_SUCCESS) {
        qCWarning(CardReaderMonitorLog) << "SCardGetStatusChange failed (reader changes):"
                   << QString::number(result, 16);
        msleep(300); // Wait before retry
        return true;
    }

    // Check if state changed
    if (readerState.dwEventState & SCARD_STATE_CHANGED) {
        qCDebug(CardReaderMonitorLog) << "Reader change detected - emitting readerListChanged()";
        Q_EMIT readerListChanged();

        // Update state for next iteration (clear CHANGED flag)
        m_lastPnPState = readerState.dwEventState & ~SCARD_STATE_CHANGED;
    }

    return true;
}

bool CardReaderMonitor::monitorAllReadersForCardChanges()
{
    if (!m_running || !m_context) {
        return false;
    }

    // Get list of all PC/SC readers
    DWORD readersLen = 0;
    LONG result = SCardListReaders(m_context, nullptr, nullptr, &readersLen);

    if (result == SCARD_E_NO_READERS_AVAILABLE) {
        // No readers available - this is normal, just continue
        msleep(300);
        return true;
    }

    if (result != SCARD_S_SUCCESS) {
        // Check for PC/SC service unavailable (e.g., pcscd restart)
        if (!checkAndHandlePcscServiceLoss(result)) {
            qCWarning(CardReaderMonitorLog) << "SCardListReaders failed (get length):"
                       << QStringLiteral("0x%1").arg(result, 0, 16);
        }
        msleep(300);
        return true;
    }

    if (readersLen == 0) {
        // No readers - continue monitoring
        msleep(300);
        return true;
    }

    // Allocate buffer and get reader names
    std::vector<char> readersBuffer(readersLen);
    result = SCardListReaders(m_context, nullptr, readersBuffer.data(), &readersLen);

    if (result != SCARD_S_SUCCESS) {
        // Check for PC/SC service unavailable (e.g., pcscd restart)
        if (!checkAndHandlePcscServiceLoss(result)) {
            qCWarning(CardReaderMonitorLog) << "SCardListReaders failed (get data):"
                       << QStringLiteral("0x%1").arg(result, 0, 16);
        }
        msleep(300);
        return true;
    }

    // Parse reader names (null-separated list, double-null terminated)
    QStringList currentReaders;
    const char *ptr = readersBuffer.data();
    while (*ptr) {
        const QString readerName = QString::fromUtf8(ptr);
        currentReaders.append(readerName);
        ptr += strlen(ptr) + 1;
    }

    if (currentReaders.isEmpty()) {
        msleep(300);
        return true;
    }

    qCDebug(CardReaderMonitorLog) << "Monitoring" << currentReaders.size() << "readers for card changes";

    // Build array of SCARD_READERSTATE structures
    std::vector<SCARD_READERSTATE> readerStates;
    std::vector<QByteArray> readerNameBytes; // Keep data alive

    for (const QString &readerName : currentReaders) {
        SCARD_READERSTATE state;
        memset(&state, 0, sizeof(state));

        // Store reader name bytes (need to keep alive during SCardGetStatusChange)
        readerNameBytes.push_back(readerName.toUtf8());
        state.szReader = readerNameBytes.back().constData();

        // Get previous state for this reader, or UNAWARE if first time
        if (m_allReaderStates.contains(readerName)) {
            state.dwCurrentState = m_allReaderStates[readerName];
        } else {
            state.dwCurrentState = SCARD_STATE_UNAWARE;
        }

        readerStates.push_back(state);
    }

    // Monitor all readers with 1 second timeout
    result = SCardGetStatusChange(m_context, 1000, readerStates.data(), readerStates.size());

    if (result == SCARD_E_TIMEOUT) {
        // Timeout is normal - no changes detected
        return true;
    }

    if (result == SCARD_E_CANCELLED) {
        qCDebug(CardReaderMonitorLog) << "SCardGetStatusChange cancelled (all readers)";
        return false;
    }

    if (result == SCARD_E_UNKNOWN_READER) {
        // Reader list changed - clear cached states and retry next iteration
        qCDebug(CardReaderMonitorLog) << "Reader list changed - clearing cached states";
        m_allReaderStates.clear();
        return true;
    }

    if (result != SCARD_S_SUCCESS) {
        // Check for PC/SC service unavailable (e.g., pcscd restart)
        if (!checkAndHandlePcscServiceLoss(result)) {
            qCWarning(CardReaderMonitorLog) << "SCardGetStatusChange failed (all readers):"
                       << QStringLiteral("0x%1").arg(result, 0, 16);
        }
        msleep(300);
        return true;
    }

    // Process state changes for each reader
    for (size_t i = 0; i < readerStates.size(); i++) {
        const SCARD_READERSTATE &state = readerStates[i];
        const QString &readerName = currentReaders[static_cast<qsizetype>(i)];
        const DWORD eventState = state.dwEventState;
        const DWORD currentState = state.dwCurrentState;

        // Check if state changed
        if (!(eventState & SCARD_STATE_CHANGED)) {
            continue;
        }

        qCDebug(CardReaderMonitorLog) << "Reader" << readerName << "state changed - current:"
                 << QString::number(currentState, 16) << "event:" << QString::number(eventState, 16)
                 << "present:" << static_cast<bool>(eventState & SCARD_STATE_PRESENT);

        // If this is first check for this reader (UNAWARE), just initialize state
        if (currentState == SCARD_STATE_UNAWARE) {
            qCDebug(CardReaderMonitorLog) << "Initial state detection for" << readerName
                     << "- present:" << static_cast<bool>(eventState & SCARD_STATE_PRESENT)
                     << "- not emitting signals";
            m_allReaderStates[readerName] = eventState & ~SCARD_STATE_CHANGED;
            continue;
        }

        // Detect card insertion - card wasn't present before, now it is
        if ((eventState & SCARD_STATE_PRESENT) && !(currentState & SCARD_STATE_PRESENT)) {
            qCDebug(CardReaderMonitorLog) << "Card inserted into" << readerName;
            Q_EMIT cardInserted(readerName);
        }

        // Detect card removal - card was present before, now it's not
        if ((currentState & SCARD_STATE_PRESENT) && !(eventState & SCARD_STATE_PRESENT)) {
            qCDebug(CardReaderMonitorLog) << "Card removed from" << readerName;
            Q_EMIT cardRemoved(readerName);
        }

        // Update cached state for this reader (clear CHANGED flag)
        m_allReaderStates[readerName] = eventState & ~SCARD_STATE_CHANGED;
    }

    return true;
}

bool CardReaderMonitor::checkAndHandlePcscServiceLoss(LONG result)
{
    // A pcscd restart surfaces in more than one way: NO_SERVICE (service gone),
    // SERVICE_STOPPED (stopping), and INVALID_HANDLE (the already-open context is
    // invalidated). Treat all three as context loss so the v2.4.0 recovery path
    // (OathDeviceManager::handlePcscServiceLost) actually runs (TASK-028).
    // Deliberately NOT a catch-all on != SCARD_S_SUCCESS: SCARD_E_NO_READERS_AVAILABLE
    // is handled separately and must not trigger context recreation.
    const bool serviceLost = (result == SCARD_E_NO_SERVICE)
                          || (result == SCARD_E_SERVICE_STOPPED)
                          || (result == SCARD_E_INVALID_HANDLE);

    if (serviceLost && m_pcscServiceAvailable) {
        qCCritical(CardReaderMonitorLog)
            << "PC/SC service lost (code" << QStringLiteral("0x%1").arg(result, 0, 16)
            << ") - emitting pcscServiceLost() for context recreation";
        m_pcscServiceAvailable = false;
        Q_EMIT pcscServiceLost();
        return true;
    }
    return false;
}

void CardReaderMonitor::resetPcscServiceState()
{
    qCDebug(CardReaderMonitorLog) << "Resetting PC/SC service availability flag";
    m_pcscServiceAvailable = true;
}

} // namespace Daemon
} // namespace YubiKeyOath
