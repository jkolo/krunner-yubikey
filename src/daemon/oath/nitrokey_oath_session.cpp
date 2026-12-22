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

NitrokeyOathSession::NitrokeyOathSession(SCARDHANDLE cardHandle,
                                         DWORD protocol,
                                         const QString &deviceId,
                                         QObject *parent)
    : YkOathSession(cardHandle, protocol, deviceId, parent)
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
    const QByteArray listResponse = sendApdu(tellsTouch ? NitrokeySecretsOathProtocol::createListCommandV1()
                                                        : NitrokeySecretsOathProtocol::createListCommand());

    if (listResponse.isEmpty()) {
        qCWarning(YubiKeyOathDeviceLog) << "Empty response from LIST";
        return Result<QList<OathCredential>>::error(i18n("Failed to list credentials"));
    }

    qCDebug(YubiKeyOathDeviceLog) << "LIST response received:" << listResponse.length() << "bytes";

    const quint16 listSw = OathProtocol::getStatusWord(listResponse);

    // Check for session loss (applet not selected)
    // NOTE: With CardTransaction doing SELECT before each operation, this should not happen
    if (listSw == OathProtocol::SW_INS_NOT_SUPPORTED || listSw == OathProtocol::SW_CLA_NOT_SUPPORTED) {
        qCWarning(YubiKeyOathDeviceLog) << "Session lost (SW=" << QString::number(listSw, 16) << ")";
        return Result<QList<OathCredential>>::error(i18n("Session lost"));
    }

    // Check for authentication requirement (locale-independent error code)
    if (listSw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        qCDebug(YubiKeyOathDeviceLog) << "Password required for LIST";
        return Result<QList<OathCredential>>::error(OathErrorCodes::PASSWORD_REQUIRED);
    }

    // Check for success
    if (listSw != 0x9000) {
        qCWarning(YubiKeyOathDeviceLog) << "LIST failed: SW=" << QString::number(listSw, 16);
        return Result<QList<OathCredential>>::error(i18n("Failed to list credentials (SW: %1)", QString::number(listSw, 16)));
    }

    QList<OathCredential> credentials = tellsTouch ? NitrokeySecretsOathProtocol::parseCredentialListV1(listResponse)
                                                   : OathProtocol::parseCredentialList(listResponse);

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

} // namespace Daemon
} // namespace YubiKeyOath
