/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>

namespace YubiKeyOath {
namespace Shared {

/// What the daemon does with a key: Connecting → Authenticating → FetchingCredentials → Ready. All states can change to Error and
/// to Disconnected.
enum class DeviceState : uint8_t {
    Disconnected = 0x00,        ///< Device physically disconnected or not initialized
    Connecting = 0x01,          ///< Establishing PC/SC connection (SCardConnect)
    Authenticating = 0x02,      ///< Loading password from KWallet or authenticating
    FetchingCredentials = 0x03, ///< Fetching credentials via CALCULATE_ALL
    Ready = 0x04,               ///< Fully initialized and ready for operations
    Error = 0xFF,               ///< Initialization or operation failed
};

/// @return A name for the log
QString deviceStateToString(DeviceState state);

/// @return Whether the daemon is still busy with the key: Connecting, Authenticating or FetchingCredentials
[[nodiscard]] bool isDeviceStateTransitional(DeviceState state);

} // namespace Shared
} // namespace YubiKeyOath
