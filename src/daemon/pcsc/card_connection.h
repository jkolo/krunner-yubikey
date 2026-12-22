/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QString>
#include <QtClassHelperMacros>

#include <expected>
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
 * All calls can take long, because they wait for other applications. NOT thread-safe, except readerName().
 */
class CardConnection
{
public:
    /// @return The connection or the PC/SC error
    static std::expected<std::unique_ptr<CardConnection>, LONG> open(const QString &readerName);

    ~CardConnection();
    Q_DISABLE_COPY_MOVE(CardConnection)

    [[nodiscard]] const QString &readerName() const { return m_readerName; }

    /**
     * @brief Keeps other applications off the card until endTransaction()
     * @return SCARD_S_SUCCESS or the PC/SC error
     *
     * If another application has reset the card, this gets a new connection first. The card has then forgotten
     * which application was selected on it, and the password.
     */
    [[nodiscard]] LONG beginTransaction();
    void endTransaction();

    /// @return The answer of the card, which ends with a status word, or the PC/SC error
    [[nodiscard]] std::expected<QByteArray, LONG> transmit(const QByteArray &command);

private:
    CardConnection(SCARDCONTEXT context, SCARDHANDLE card, const QString &readerName);

    /// @return SCARD_W_RESET_CARD if the connection has to be replaced first
    LONG tryToBeginTransaction();
    /// Makes the connection usable after a reset. If that fails, it can be tried again.
    LONG reconnect();

    const SCARDCONTEXT m_context;
    SCARDHANDLE m_card;
    const QString m_readerName;
};

} // namespace Daemon
} // namespace YubiKeyOath
