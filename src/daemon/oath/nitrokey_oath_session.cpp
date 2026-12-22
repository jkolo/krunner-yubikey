/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "nitrokey_oath_session.h"
#include "../logging_categories.h"
#include "../utils/secure_logging.h"
#include "oath_error_codes.h"
#include <KLocalizedString>
#include <QDateTime>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

NitrokeyOathSession::NitrokeyOathSession(CardConnection &card, const QString &deviceId)
    : YkOathSession(card, deviceId)
{
    // Override with Nitrokey-specific protocol implementation
    m_oathProtocol = std::make_unique<NitrokeySecretsOathProtocol>();
    qCDebug(YubiKeyOathDeviceLog) << "NitrokeyOathSession created for device" << deviceId;
}

NitrokeyOathSession::~NitrokeyOathSession()
{
    qCDebug(YubiKeyOathDeviceLog) << "NitrokeyOathSession destroyed for device" << m_deviceId;
}

Result<QList<OathCredential>> NitrokeyOathSession::calculateAll()
{
    qCDebug(YubiKeyOathDeviceLog) << "calculateAll() (Nitrokey) for device" << m_deviceId;

    // Since firmware 1.5, the list can tell which accounts need a touch
    const bool tellsTouch = m_firmwareVersion >= Version(4, 11, 0);
    const Result<QByteArray> response = list(tellsTouch ? NitrokeySecretsOathProtocol::createListCommandV1()
                                                        : NitrokeySecretsOathProtocol::createListCommand());
    if (response.isError()) {
        return Result<QList<OathCredential>>::error(response.error());
    }
    QList<OathCredential> credentials = tellsTouch ? NitrokeySecretsOathProtocol::parseCredentialListV1(response.value())
                                                   : OathProtocol::parseCredentialList(response.value());

    // Set device ID for all credentials
    for (auto &cred : credentials) {
        cred.deviceId = m_deviceId;
    }

    qCDebug(YubiKeyOathDeviceLog) << "Listed" << credentials.size() << "credentials," << (tellsTouch ? "with" : "without")
                                   << "touch flags";

    // Debug: Log each credential with touch flag
    for (const auto& cred : credentials) {
        qCDebug(YubiKeyOathDeviceLog) << "  Credential:" << cred.originalName
                                       << "touch=" << cred.requiresTouch
                                       << "type=" << (cred.isTotp ? "TOTP" : "HOTP")
                                       << "period=" << cred.period;
    }

    return Result<QList<OathCredential>>::success(credentials);
}

Result<QStringList> NitrokeyOathSession::storedNames()
{
    const Result<QByteArray> response = list(NitrokeySecretsOathProtocol::createListCommand());
    if (response.isError()) {
        return Result<QStringList>::error(response.error());
    }
    QStringList names;
    for (const QByteArray &entry : OathProtocol::listEntries(response.value())) {
        names.append(QString::fromUtf8(entry.mid(1)));  // after the type and the algorithm
    }
    return Result<QStringList>::success(names);
}

Result<QByteArray> NitrokeyOathSession::list(const QByteArray &command)
{
    const QByteArray response = sendApdu(command);

    if (response.isEmpty()) {
        qCWarning(YubiKeyOathDeviceLog) << "Empty response from LIST";
        return Result<QByteArray>::error(i18n("Failed to list credentials"));
    }

    const quint16 sw = OathProtocol::getStatusWord(response);

    // Check for session loss (applet not selected)
    // NOTE: With CardTransaction doing SELECT before each operation, this should not happen
    if (sw == OathProtocol::SW_INS_NOT_SUPPORTED || sw == OathProtocol::SW_CLA_NOT_SUPPORTED) {
        qCWarning(YubiKeyOathDeviceLog) << "Session lost (SW=" << QString::number(sw, 16) << ")";
        return Result<QByteArray>::error(i18n("Session lost"));
    }

    // Check for authentication requirement (locale-independent error code)
    if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        qCDebug(YubiKeyOathDeviceLog) << "Password required for LIST";
        return Result<QByteArray>::error(OathErrorCodes::PASSWORD_REQUIRED);
    }

    if (!OathProtocol::isSuccess(sw)) {
        qCWarning(YubiKeyOathDeviceLog) << "LIST failed: SW=" << QString::number(sw, 16);
        return Result<QByteArray>::error(i18n("Failed to list credentials (SW: %1)", QString::number(sw, 16)));
    }
    return Result<QByteArray>::success(response);
}

} // namespace Daemon
} // namespace YubiKeyOath
