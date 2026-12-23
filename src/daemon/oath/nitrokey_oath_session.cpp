/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "nitrokey_oath_session.h"

namespace YubiKeyOath {
namespace Daemon {

NitrokeyOathSession::NitrokeyOathSession(CardConnection &card)
    // It knows GET RESPONSE of ISO 7816-4 and drops the rest of an answer if another command follows
    : YkOathSession(card, {.nextPartInstruction = 0xC0, .calculateExpectsData = true})
{
}

OathResult<QList<OathCredential>> NitrokeyOathSession::calculateAll()
{
    // Since firmware 1.5, the list can tell which accounts need a touch
    const bool tellsTouch = selected().version >= Version(4, 11, 0);
    return ask(OathProtocol::createListCommand(tellsTouch)).and_then([tellsTouch](const QByteArray &answer) {
        return understood(OathProtocol::parseListResponse(answer, tellsTouch));
    });
}

OathResult<QStringList> NitrokeyOathSession::storedNames()
{
    return ask(OathProtocol::createListCommand()).and_then([](const QByteArray &answer) {
        return understood(OathProtocol::parseListedNames(answer));
    });
}

bool NitrokeyOathSession::canBeOld(const OathProtocol::SelectResponse &answer)
{
    return answer.serialNumber == 0 && answer.version.major() == 4;  // 4.8 to 4.10 is the version of its OATH application
}

QString NitrokeyOathSession::idOf(const OathProtocol::SelectResponse &answer) const
{
    // On an NFC reader, another key can take the place of the Nitrokey
    return canBeOld(answer) ? QStringLiteral("4e6974726f6b6579") : answer.deviceId;  // "Nitrokey" in ASCII
}

OathResult<DeviceDetails> NitrokeyOathSession::readDetails()
{
    return DeviceDetails{
        .model = DeviceModel::nitrokey3(),
        .firmwareVersion = selected().version,
        .serialNumber = selected().serialNumber,
    };
}

} // namespace Daemon
} // namespace YubiKeyOath
