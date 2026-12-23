/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../oath_error.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QString>
#include <QtClassHelperMacros>

#include <atomic>
#include <memory>

// PC/SC types
#ifdef __APPLE__
#include <PCSC/winscard.h>
#include <PCSC/wintypes.h>
#else
#include <winscard.h>
#endif

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Connection to the card in a reader, which other applications can use as well
 *
 * It has a PC/SC context of its own: PC/SC locks a context during every call, and a call can last until
 * somebody touches the key.
 *
 * All calls can take long, because they wait for other applications. NOT thread-safe, except readerName()
 * and setRateLimitMs().
 */
class CardConnection
{
public:
    static OathResult<std::unique_ptr<CardConnection>> open(const QString &readerName);

    ~CardConnection();
    Q_DISABLE_COPY_MOVE(CardConnection)

    [[nodiscard]] const QString &readerName() const { return m_readerName; }

    /**
     * @brief Keeps other applications off the card until endTransaction()
     *
     * If another application has reset the card, this gets a new connection first. The card has then forgotten
     * which application was selected on it, and the password.
     */
    [[nodiscard]] OathResult<void> beginTransaction();
    void endTransaction();

    /// @return The answer of the card, which ends with a status word
    [[nodiscard]] OathResult<QByteArray> transmit(const QByteArray &command);

    /// Some readers need a pause between two commands
    void setRateLimitMs(int intervalMs) { m_rateLimitMs = intervalMs; }

private:
    CardConnection(SCARDCONTEXT context, SCARDHANDLE card, QString readerName);

    /// @return SCARD_W_RESET_CARD if the connection has to be replaced first
    LONG tryToBeginTransaction();
    /// Makes the connection usable after a reset. If that fails, it can be tried again.
    LONG reconnect();

    const SCARDCONTEXT m_context;
    SCARDHANDLE m_card;
    const QString m_readerName;
    QElapsedTimer m_sinceLastCommand;
    std::atomic<int> m_rateLimitMs = 0;
};

} // namespace Daemon
} // namespace YubiKeyOath
