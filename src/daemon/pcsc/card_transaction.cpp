/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "card_transaction.h"
#include "card_connection.h"
#include "../logging_categories.h"

#include <KLocalizedString>
#include <QLoggingCategory>

namespace YubiKeyOath {
namespace Daemon {

CardTransaction::CardTransaction(CardConnection &card,
                               IOathSelector *session,
                               bool skipOathSelect)
    : m_card(card)
{
    // Step 1: Begin PC/SC transaction (blocks other applications)
    const LONG result = m_card.beginTransaction();
    if (result != SCARD_S_SUCCESS) {
        m_error = i18n("Could not access the card (SCardBeginTransaction: 0x%1)", QString::number(result, 16));
        qCWarning(YubiKeyPcscLog) << m_error;
        return;
    }

    m_transactionStarted = true;
    qCDebug(YubiKeyPcscLog) << "PC/SC transaction started successfully";

    // Step 2: Select OATH applet (unless skipped for non-OATH operations)
    if (!skipOathSelect) {
        // Validate session pointer when SELECT is required
        if (!session) {
            m_error = QStringLiteral("Session pointer is null but SELECT OATH is required");
            qCWarning(YubiKeyPcscLog) << m_error;
            // Keep m_transactionStarted = true so destructor will call EndTransaction
            return;
        }

        qCDebug(YubiKeyPcscLog) << "Selecting OATH applet";

        QByteArray challenge;
        Version firmwareVersion;
        const auto selectResult = session->selectOathApplication(challenge, firmwareVersion);

        if (selectResult.isError()) {
            m_error = i18n("SELECT OATH failed: %1", selectResult.error());
            qCWarning(YubiKeyPcscLog) << m_error;
            // Keep m_transactionStarted = true so destructor will call EndTransaction
            return;
        }

        qCDebug(YubiKeyPcscLog) << "OATH applet selected successfully";
    } else {
        qCDebug(YubiKeyPcscLog) << "Skipping OATH applet selection (skipOathSelect=true)";
    }
}

CardTransaction::~CardTransaction()
{
    if (m_transactionStarted) {
        m_card.endTransaction();
        qCDebug(YubiKeyPcscLog) << "PC/SC transaction ended";
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
