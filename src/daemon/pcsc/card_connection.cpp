/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "card_connection.h"
#include "../logging_categories.h"

#include <QScopeGuard>
#include <QThread>

#include <utility>

namespace YubiKeyOath {
namespace Daemon {

namespace {

constexpr int MAX_RECONNECTS = 3;  ///< Somebody can reset the card again before the transaction begins
constexpr qsizetype MAX_ANSWER = 4096;

LONG connectTo(SCARDCONTEXT context, const QString &readerName, SCARDHANDLE &card)
{
    const QByteArray reader = readerName.toUtf8();
    DWORD protocol = 0;
    LONG error = SCardConnect(context, reader.constData(), SCARD_SHARE_SHARED, SCARD_PROTOCOL_T1, &card, &protocol);
    if (error != SCARD_W_UNPOWERED_CARD) {
        return error;
    }

    // Usually, SCardConnect() turns a card on again. But if another application uses SCardReconnect() first, PC/SC
    // believes that the card has power. Then somebody has to reset it, for which a connection to its reader is enough.
    error = SCardConnect(context, reader.constData(), SCARD_SHARE_DIRECT, 0, &card, &protocol);
    if (error != SCARD_S_SUCCESS) {
        return error;
    }
    error = SCardReconnect(card, SCARD_SHARE_SHARED, SCARD_PROTOCOL_T1, SCARD_RESET_CARD, &protocol);
    if (error != SCARD_S_SUCCESS) {
        SCardDisconnect(card, SCARD_LEAVE_CARD);
    }
    return error;
}

OathError toOathError(LONG error)
{
    qCDebug(YubiKeyPcscLog) << "PC/SC error" << Qt::hex << error;  // The caller knows whether it has to be reported
    switch (error) {
    case SCARD_W_REMOVED_CARD:
    case SCARD_E_NO_SMARTCARD:
    case SCARD_E_READER_UNAVAILABLE:
    case SCARD_E_UNKNOWN_READER:
    case SCARD_E_NO_SERVICE:
    case SCARD_E_SERVICE_STOPPED:
    case SCARD_F_COMM_ERROR:      // the service has stopped during the call
    case SCARD_E_INVALID_HANDLE:  // from before the service was restarted
    case SCARD_E_INVALID_VALUE:   // the reader of a USB key has disappeared together with the key
        return {.kind = OathError::Kind::CardGone};
    case SCARD_E_SHARING_VIOLATION:
        return {.kind = OathError::Kind::CardBusy};
    case SCARD_E_PROTO_MISMATCH:  // All keys know T=1, but many other cards do not
        return {.kind = OathError::Kind::NotSupported};
    default:
        return {.kind = OathError::Kind::Pcsc, .code = static_cast<quint32>(error)};
    }
}

} // namespace

OathResult<std::unique_ptr<CardConnection>> CardConnection::open(const QString &readerName)
{
    SCARDCONTEXT context = 0;
    if (const LONG error = SCardEstablishContext(SCARD_SCOPE_SYSTEM, nullptr, nullptr, &context); error != SCARD_S_SUCCESS) {
        return std::unexpected(toOathError(error));
    }
    auto releaseContext = qScopeGuard([context] { SCardReleaseContext(context); });

    SCARDHANDLE card = 0;
    if (const LONG error = connectTo(context, readerName, card); error != SCARD_S_SUCCESS) {
        return std::unexpected(toOathError(error));
    }
    releaseContext.dismiss();
    return std::unique_ptr<CardConnection>(new CardConnection(context, card, readerName));
}

CardConnection::CardConnection(SCARDCONTEXT context, SCARDHANDLE card, QString readerName)
    : m_context(context)
    , m_card(card)
    , m_readerName(std::move(readerName))
{
}

CardConnection::~CardConnection()
{
    SCardDisconnect(m_card, SCARD_LEAVE_CARD);
    SCardReleaseContext(m_context);
}

OathResult<void> CardConnection::beginTransaction()
{
    LONG error = tryToBeginTransaction();
    for (int i = 0; error == SCARD_W_RESET_CARD && i < MAX_RECONNECTS; ++i) {
        qCInfo(YubiKeyPcscLog) << "Another application has reset the card in" << m_readerName;
        error = reconnect();
        if (error == SCARD_S_SUCCESS) {
            error = tryToBeginTransaction();
        }
    }
    if (error != SCARD_S_SUCCESS) {
        return std::unexpected(toOathError(error));
    }
    return {};
}

LONG CardConnection::tryToBeginTransaction()
{
    const LONG error = SCardBeginTransaction(m_card);
    if (error != SCARD_S_SUCCESS) {
        return error;
    }

    // PC/SC does not tell about a reset that happens while somebody connects to the card. No command would work then,
    // because the card has no power any more or PC/SC has forgotten the protocol.
    DWORD state = 0;
    DWORD protocol = 0;
    const LONG statusError = SCardStatus(m_card, nullptr, nullptr, &state, &protocol, nullptr, nullptr);
    if (statusError == SCARD_S_SUCCESS && (state & SCARD_POWERED) != 0 && protocol == SCARD_PROTOCOL_T1) {
        return SCARD_S_SUCCESS;
    }
    endTransaction();
    return statusError == SCARD_S_SUCCESS ? SCARD_W_RESET_CARD : statusError;
}

LONG CardConnection::reconnect()
{
    // SCardReconnect() would be enough after a mere reset. But ykman even turns the power of the card off, and
    // only SCardConnect() turns it on again.
    SCARDHANDLE newCard = 0;
    const LONG error = connectTo(m_context, m_readerName, newCard);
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

OathResult<QByteArray> CardConnection::transmit(const QByteArray &command)
{
    if (const qint64 pause = m_sinceLastCommand.isValid() ? m_rateLimitMs - m_sinceLastCommand.elapsed() : 0; pause > 0) {
        QThread::msleep(pause);
    }

    const SCARD_IO_REQUEST protocol{.dwProtocol = SCARD_PROTOCOL_T1, .cbPciLength = sizeof(SCARD_IO_REQUEST)};
    QByteArray answer(MAX_ANSWER, Qt::Uninitialized);
    auto length = static_cast<DWORD>(answer.size());
    const LONG error = SCardTransmit(m_card, &protocol,
                                     reinterpret_cast<const BYTE *>(command.constData()), static_cast<DWORD>(command.size()),
                                     nullptr, reinterpret_cast<BYTE *>(answer.data()), &length);
    m_sinceLastCommand.start();
    if (error != SCARD_S_SUCCESS) {
        return std::unexpected(toOathError(error));
    }
    answer.truncate(static_cast<qsizetype>(length));
    return answer;
}

} // namespace Daemon
} // namespace YubiKeyOath
