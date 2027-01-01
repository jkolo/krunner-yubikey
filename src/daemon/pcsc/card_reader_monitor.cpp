/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "card_reader_monitor.h"
#include "../logging_categories.h"

#include <QMutexLocker>

#include <utility>
#include <vector>

namespace YubiKeyOath {
namespace Daemon {

namespace {

/// Name of a pseudo reader. Its state changes when a reader is added or removed.
constexpr auto PNP_NOTIFICATION = R"(\\?PnP?\Notification)";

constexpr DWORD WAIT_MS = 1000;
constexpr int SERVICE_RETRY_MS = 1000;
constexpr int ERROR_PAUSE_MS = 300;

/// PC/SC keeps a counter in the upper half of a state
constexpr int COUNTER_SHIFT = 16;

/**
 * A restart of pcscd shows up in more than one way (TASK-028), as SCARD_F_COMM_ERROR if it happens
 * during a call. Everything else is no reason to give up the context.
 */
bool isServiceLost(LONG error)
{
    return error == SCARD_E_NO_SERVICE || error == SCARD_E_SERVICE_STOPPED || error == SCARD_E_INVALID_HANDLE
        || error == SCARD_F_COMM_ERROR;
}

} // namespace

CardReaderMonitor::CardReaderMonitor(QObject *parent)
    : QThread(parent)
{
}

CardReaderMonitor::~CardReaderMonitor()
{
    stopMonitoring();
}

void CardReaderMonitor::startMonitoring()
{
    if (!m_running.exchange(true)) {
        qCDebug(CardReaderMonitorLog) << "Starting";
        start();
    }
}

void CardReaderMonitor::stopMonitoring()
{
    m_running = false;
    wakeUp();
    while (!wait(100)) {
        wakeUp();
    }
}

void CardReaderMonitor::wakeUp()
{
    const QMutexLocker locker(&m_mutex);
    m_stopping.wakeAll();
    if (m_context != 0) {
        SCardCancel(m_context);  // has no effect if the thread is not waiting yet
    }
}

void CardReaderMonitor::run()
{
    LONG lastResult = SCARD_S_SUCCESS;
    while (m_running) {
        SCARDCONTEXT context = 0;
        const LONG result = SCardEstablishContext(SCARD_SCOPE_SYSTEM, nullptr, nullptr, &context);
        if (result == SCARD_S_SUCCESS) {
            {
                const QMutexLocker locker(&m_mutex);
                m_context = context;
            }
            m_readers.clear();
            m_readerEvents = 0;
            while (m_running && watchReaders()) {
            }
            {
                const QMutexLocker locker(&m_mutex);
                m_context = 0;
            }
            SCardReleaseContext(context);
            if (m_running) {
                qCWarning(CardReaderMonitorLog) << "PC/SC service lost";
                Q_EMIT pcscServiceLost();
            }
        } else if (result != lastResult) {
            qCWarning(CardReaderMonitorLog) << "Waiting for the PC/SC service, error" << Qt::hex << result;
        }
        lastResult = result;
        endFirstLook();

        const QMutexLocker locker(&m_mutex);
        if (m_running) {
            m_stopping.wait(&m_mutex, SERVICE_RETRY_MS);
        }
    }
}

bool CardReaderMonitor::watchReaders()
{
    const auto handleError = [this](const char *function, LONG error) {
        qCWarning(CardReaderMonitorLog) << function << "failed with error" << Qt::hex << error;
        if (isServiceLost(error)) {
            return false;
        }
        endFirstLook();  // It may go on like that
        msleep(ERROR_PAUSE_MS);
        return true;
    };

    DWORD length = 0;
    LONG result = SCardListReaders(m_context, nullptr, nullptr, &length);
    QByteArray names(static_cast<qsizetype>(length), '\0');
    if (result == SCARD_S_SUCCESS) {
        result = SCardListReaders(m_context, nullptr, names.data(), &length);
    }
    if (result == SCARD_E_INSUFFICIENT_BUFFER) {
        return true;  // A reader was added between the two calls
    }
    if (result != SCARD_S_SUCCESS && result != SCARD_E_NO_READERS_AVAILABLE) {
        return handleError("SCardListReaders()", result);
    }
    updateReaderList(names.split('\0'));
    if (m_readers.isEmpty()) {
        endFirstLook();  // Without waiting for a change
    }

    // One wait for everything: while waiting for one thing only, the monitor would miss the others
    std::vector<SCARD_READERSTATE> states(static_cast<size_t>(m_readers.size()) + 1);
    states.front().szReader = PNP_NOTIFICATION;
    states.front().dwCurrentState = m_readerEvents << COUNTER_SHIFT;
    auto state = states.begin();
    for (const auto &[reader, readerState] : std::as_const(m_readers).asKeyValueRange()) {
        ++state;
        state->szReader = reader.constData();
        state->dwCurrentState = readerState;
    }

    result = SCardGetStatusChange(m_context, WAIT_MS, states.data(), states.size());
    if (result == SCARD_E_CANCELLED || result == SCARD_E_UNKNOWN_READER) {
        return true;  // Stopped, or a reader was removed after it was listed
    }
    if (result != SCARD_S_SUCCESS && result != SCARD_E_TIMEOUT) {
        return handleError("SCardGetStatusChange()", result);
    }

    // PC/SC fills in the states after a timeout as well
    countReaderEvents(states.front().dwEventState >> COUNTER_SHIFT, result == SCARD_E_TIMEOUT);
    bool areAllKnown = true;
    for (state = std::next(states.begin()); state != states.end(); ++state) {
        const DWORD readerState = state->dwEventState & ~SCARD_STATE_CHANGED;
        areAllKnown = areAllKnown && readerState != SCARD_STATE_UNAWARE;
        updateReader(QByteArray(state->szReader), readerState);
    }
    if (areAllKnown || result == SCARD_E_TIMEOUT) {
        endFirstLook();
    }
    return true;
}

void CardReaderMonitor::endFirstLook()
{
    if (std::exchange(m_isFirstLook, false)) {
        Q_EMIT firstLookDone();
    }
}

void CardReaderMonitor::updateReaderList(const QList<QByteArray> &readers)
{
    const QList<QByteArray> knownReaders = m_readers.keys();
    for (const QByteArray &reader : knownReaders) {
        if (!readers.contains(reader)) {
            removeReader(reader);
        }
    }
    for (const QByteArray &reader : readers) {
        if (!reader.isEmpty() && !m_readers.contains(reader)) {
            m_readers.insert(reader, SCARD_STATE_UNAWARE);
            --m_unseenEvents;
        }
    }

    if (m_unseenEvents >= 2) {
        // A reader was removed and added again so quickly that its name was never missing. It is not
        // known which one, so all cards count as new. Two readers that PC/SC cannot use look the same,
        // and then the cards are connected to again for nothing.
        qCDebug(CardReaderMonitorLog) << "A reader was replaced";
        for (auto it = m_readers.begin(); it != m_readers.end(); ++it) {
            if (std::exchange(it.value(), SCARD_STATE_UNAWARE) & SCARD_STATE_PRESENT) {
                Q_EMIT cardRemoved(QString::fromUtf8(it.key()));
            }
        }
        m_unseenEvents = 0;
    }
}

void CardReaderMonitor::updateReader(const QByteArray &reader, DWORD state)
{
    if (state & SCARD_STATE_UNKNOWN) {
        removeReader(reader);
        return;
    }

    DWORD &knownState = m_readers[reader];
    const bool hadCard = knownState & SCARD_STATE_PRESENT;
    const bool hasCard = state & SCARD_STATE_PRESENT;
    const bool isReplaced = hadCard && hasCard && (knownState >> COUNTER_SHIFT) != (state >> COUNTER_SHIFT);

    // The state of a new reader is not known at first. The next wait has to end when there is a card
    // in it, while SCARD_STATE_UNAWARE would end that wait at once, again and again.
    knownState = state == SCARD_STATE_UNAWARE ? SCARD_STATE_EMPTY : state;

    if ((hadCard && !hasCard) || isReplaced) {
        qCDebug(CardReaderMonitorLog) << "Card removed from" << reader;
        Q_EMIT cardRemoved(QString::fromUtf8(reader));
    }
    if ((hasCard && !hadCard) || isReplaced) {
        qCDebug(CardReaderMonitorLog) << "Card inserted into" << reader;
        Q_EMIT cardInserted(QString::fromUtf8(reader));
    }
}

void CardReaderMonitor::removeReader(const QByteArray &reader)
{
    qCDebug(CardReaderMonitorLog) << "Reader removed:" << reader;
    if (m_readers.take(reader) & SCARD_STATE_PRESENT) {
        Q_EMIT cardRemoved(QString::fromUtf8(reader));
    }
    --m_unseenEvents;
}

void CardReaderMonitor::countReaderEvents(DWORD readerEvents, bool nothingChanged)
{
    const bool isComparable = m_readerEvents != 0 && readerEvents >= m_readerEvents;
    if (isComparable && (!nothingChanged || readerEvents != m_readerEvents)) {
        m_unseenEvents += static_cast<int>(readerEvents - m_readerEvents);
    } else {
        // PC/SC counts an event shortly after it can be seen. If there is a difference even after a
        // quiet wait, it is because PC/SC counts a reader with two slots once, and a reader that it
        // cannot use too.
        m_unseenEvents = 0;
    }
    m_readerEvents = readerEvents;
}

} // namespace Daemon
} // namespace YubiKeyOath
