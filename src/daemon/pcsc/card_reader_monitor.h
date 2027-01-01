/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QMutex>
#include <QString>
#include <QThread>
#include <QWaitCondition>
#include <atomic>

extern "C" {
#include <winscard.h>
}

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Watches the PC/SC readers in a thread of its own and tells when cards come and go
 *
 * A USB key is a reader with a card in it, an NFC key is a card on a reader. The monitor reports
 * both in the same way, and also the cards that are already there when it starts.
 *
 * It has a PC/SC context of its own, because a context is locked for as long as
 * SCardGetStatusChange() waits. If the PC/SC service does not run, the monitor waits for it.
 */
class CardReaderMonitor : public QThread
{
    Q_OBJECT

public:
    explicit CardReaderMonitor(QObject *parent = nullptr);
    ~CardReaderMonitor() override;

    void startMonitoring();

    /**
     * @brief Stops the thread and waits for its end
     *
     * Signals that are already on their way to another thread still arrive there.
     */
    void stopMonitoring();

Q_SIGNALS:
    /// A card is ready to be connected to. For each reader, cardRemoved() comes before the next one.
    void cardInserted(const QString &readerName);

    /// The card is gone, alone or together with its reader. Handles of this card are useless now.
    void cardRemoved(const QString &readerName);

    /**
     * @brief Comes once, after the signals for the cards that were there at the start
     *
     * Also if there are none, if there is no PC/SC service, or if a reader does not tell its state within a second.
     */
    void firstLookDone();

    /**
     * @brief The PC/SC service stopped, so all card handles are useless now
     *
     * Stands for cardRemoved() of all cards. When the service is back, cardInserted() comes for
     * every card.
     */
    void pcscServiceLost();

protected:
    void run() override;

private:
    /**
     * @brief Ends whatever the thread is waiting for
     */
    void wakeUp();

    /**
     * @brief Looks once at all readers and waits for a change, but not longer than a second
     * @return False if the PC/SC service is gone
     */
    bool watchReaders();
    void endFirstLook();
    void updateReaderList(const QList<QByteArray> &readers);
    void updateReader(const QByteArray &reader, DWORD state);
    void removeReader(const QByteArray &reader);
    void countReaderEvents(DWORD readerEvents, bool nothingChanged);

    std::atomic<bool> m_running = false;
    QMutex m_mutex;  ///< keeps m_context open while stopMonitoring() uses it
    QWaitCondition m_stopping;
    SCARDCONTEXT m_context = 0;

    // Only used in run()
    bool m_isFirstLook = true;
    QMap<QByteArray, DWORD> m_readers;  ///< state of each reader when last seen
    DWORD m_readerEvents = 0;  ///< how often PC/SC has added or removed a reader, 0 if not known
    int m_unseenEvents = 0;    ///< how many of these the monitor has not seen (yet)
};

} // namespace Daemon
} // namespace YubiKeyOath
