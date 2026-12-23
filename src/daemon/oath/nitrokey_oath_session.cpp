/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "nitrokey_oath_session.h"
#include "../logging_categories.h"
#include "oath_error_codes.h"
#include <KLocalizedString>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

NitrokeyOathSession::NitrokeyOathSession(CardConnection &card, const QString &deviceId)
    // It knows GET RESPONSE of ISO 7816-4 and drops the rest of an answer if another command follows
    : YkOathSession(card, deviceId, {.nextPartInstruction = 0xC0, .calculateExpectsData = true})
{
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
    const Result<QByteArray> response = list(tellsTouch);
    if (response.isError()) {
        return Result<QList<OathCredential>>::error(response.error());
    }
    auto parsed = OathProtocol::parseListResponse(response.value(), tellsTouch);
    if (!parsed) {
        qCWarning(YubiKeyOathDeviceLog) << "The answer to LIST is not complete";
        return Result<QList<OathCredential>>::error(i18n("Failed to list credentials"));
    }
    QList<OathCredential> &credentials = *parsed;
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
    const Result<QByteArray> response = list(false);
    if (response.isError()) {
        return Result<QStringList>::error(response.error());
    }
    const std::optional<QStringList> names = OathProtocol::parseListedNames(response.value());
    return names ? Result<QStringList>::success(*names) : Result<QStringList>::error(i18n("Failed to list credentials"));
}

Result<QByteArray> NitrokeyOathSession::list(bool withProperties)
{
    const std::optional<ResponseApdu> response = send(OathProtocol::createListCommand(withProperties));
    if (!response) {
        return Result<QByteArray>::error(i18n("Failed to list credentials"));
    }
    if (response->isSuccess()) {
        return Result<QByteArray>::success(response->data);
    }
    const quint16 sw = response->statusWord;
    qCWarning(YubiKeyOathDeviceLog) << "LIST failed: SW=" << QString::number(sw, 16);

    // Check for session loss (applet not selected)
    // NOTE: With CardTransaction doing SELECT before each operation, this should not happen
    if (sw == OathProtocol::SW_INS_NOT_SUPPORTED || sw == OathProtocol::SW_CLA_NOT_SUPPORTED) {
        return Result<QByteArray>::error(i18n("Session lost"));
    }
    if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        return Result<QByteArray>::error(OathErrorCodes::PASSWORD_REQUIRED);
    }
    return Result<QByteArray>::error(i18n("Failed to list credentials (SW: %1)", QString::number(sw, 16)));
}

} // namespace Daemon
} // namespace YubiKeyOath
