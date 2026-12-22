/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "card_connection.h"
#include "../logging_categories.h"

#include <QScopeGuard>

#include <utility>

namespace YubiKeyOath {
namespace Daemon {

namespace {

constexpr int MAX_RECONNECTS = 3;  ///< Somebody can reset the card again before the transaction begins
constexpr qsizetype MAX_ANSWER = 4096;

LONG connectTo(SCARDCONTEXT context, const QString &readerName, SCARDHANDLE &card)
{
    DWORD protocol = 0;
    return SCardConnect(context, readerName.toUtf8().constData(), SCARD_SHARE_SHARED, SCARD_PROTOCOL_T1, &card, &protocol);
}

} // namespace

std::expected<std::unique_ptr<CardConnection>, LONG> CardConnection::open(const QString &readerName)
{
    SCARDCONTEXT context = 0;
    if (const LONG error = SCardEstablishContext(SCARD_SCOPE_SYSTEM, nullptr, nullptr, &context); error != SCARD_S_SUCCESS) {
        return std::unexpected(error);
    }
    auto releaseContext = qScopeGuard([context] { SCardReleaseContext(context); });

    SCARDHANDLE card = 0;
    if (const LONG error = connectTo(context, readerName, card); error != SCARD_S_SUCCESS) {
        return std::unexpected(error);
    }
    releaseContext.dismiss();
    return std::unique_ptr<CardConnection>(new CardConnection(context, card, readerName));
}

CardConnection::CardConnection(SCARDCONTEXT context, SCARDHANDLE card, const QString &readerName)
    : m_context(context)
    , m_card(card)
    , m_readerName(readerName)
{
}

CardConnection::~CardConnection()
{
    SCardDisconnect(m_card, SCARD_LEAVE_CARD);
    SCardReleaseContext(m_context);
}

LONG CardConnection::beginTransaction()
{
    LONG error = SCardBeginTransaction(m_card);
    for (int i = 0; error == SCARD_W_RESET_CARD && i < MAX_RECONNECTS; ++i) {
        qCInfo(YubiKeyPcscLog) << "Another application has reset the card in" << m_readerName;
        error = reconnect();
        if (error == SCARD_S_SUCCESS) {
            error = SCardBeginTransaction(m_card);
        }
    }
    return error;
}

LONG CardConnection::reconnect()
{
    // SCardReconnect() would be enough after a mere reset. But ykman even turns the power of the card off, and
    // only SCardConnect() turns it on again.
    SCARDHANDLE newCard = 0;
    const LONG error = connectTo(m_context, m_readerName, newCard);
    if (error == SCARD_W_UNPOWERED_CARD) {
        // Another application has used SCardReconnect() nevertheless. PC/SC now believes that the card has power,
        // so nobody can connect to it until somebody resets it.
        DWORD protocol = 0;
        return SCardReconnect(m_card, SCARD_SHARE_SHARED, SCARD_PROTOCOL_T1, SCARD_RESET_CARD, &protocol);
    }
    if (error == SCARD_S_SUCCESS) {
        SCardDisconnect(std::exchange(m_card, newCard), SCARD_LEAVE_CARD);
    }
    return error;
}

void CardConnection::endTransaction()
{
    if (const LONG error = SCardEndTransaction(m_card, SCARD_LEAVE_CARD); error != SCARD_S_SUCCESS) {
        qCWarning(YubiKeyPcscLog) << "Could not end the transaction, error" << Qt::hex << error;
    }
}

std::expected<QByteArray, LONG> CardConnection::transmit(const QByteArray &command)
{
    const SCARD_IO_REQUEST protocol{.dwProtocol = SCARD_PROTOCOL_T1, .cbPciLength = sizeof(SCARD_IO_REQUEST)};
    QByteArray answer(MAX_ANSWER, Qt::Uninitialized);
    auto length = static_cast<DWORD>(answer.size());
    const LONG error = SCardTransmit(m_card, &protocol,
                                     reinterpret_cast<const BYTE *>(command.constData()), static_cast<DWORD>(command.size()),
                                     nullptr, reinterpret_cast<BYTE *>(answer.data()), &length);
    if (error != SCARD_S_SUCCESS) {
        return std::unexpected(error);
    }
    answer.truncate(static_cast<qsizetype>(length));
    return answer;
}

} // namespace Daemon
} // namespace YubiKeyOath
