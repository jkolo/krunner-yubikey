/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "device_state.h"

namespace YubiKeyOath {
namespace Shared {

QString deviceStateToString(DeviceState state)
{
    switch (state) {
    case DeviceState::Disconnected:
        return QStringLiteral("disconnected");
    case DeviceState::Connecting:
        return QStringLiteral("connecting");
    case DeviceState::Authenticating:
        return QStringLiteral("authenticating");
    case DeviceState::FetchingCredentials:
        return QStringLiteral("fetching_credentials");
    case DeviceState::Ready:
        return QStringLiteral("ready");
    case DeviceState::Error:
        return QStringLiteral("error");
    default:
        return QStringLiteral("disconnected");
    }
}

bool isDeviceStateTransitional(DeviceState state)
{
    return state == DeviceState::Connecting ||
           state == DeviceState::Authenticating ||
           state == DeviceState::FetchingCredentials;
}

} // namespace Shared
} // namespace YubiKeyOath
