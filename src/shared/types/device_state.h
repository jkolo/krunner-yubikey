/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QString>

namespace YubiKeyOath {
namespace Shared {

/**
 * @brief Device lifecycle states
 *
 * Represents the current state of an OATH device throughout its lifecycle.
 * Enables async initialization and provides UI feedback during long operations.
 *
 * State transitions:
 * - Disconnected → Connecting → Authenticating → FetchingCredentials → Ready
 * - Any state → Error (on failure)
 * - Ready → Disconnected (on removal)
 */
enum class DeviceState : uint8_t {
    Disconnected = 0x00,        ///< Device physically disconnected or not initialized
    Connecting = 0x01,          ///< Establishing PC/SC connection (SCardConnect)
    Authenticating = 0x02,      ///< Loading password from KWallet or authenticating
    FetchingCredentials = 0x03, ///< Fetching credentials via CALCULATE_ALL
    Ready = 0x04,               ///< Fully initialized and ready for operations
    Error = 0xFF                ///< Initialization or operation failed
};

/**
 * @brief Converts device state to string representation
 *
 * Returns programmatic string for D-Bus serialization and logging.
 *
 * @param state Device state
 * @return String representation ("disconnected", "connecting", "authenticating",
 *         "fetching_credentials", "ready", "error")
 */
QString deviceStateToString(DeviceState state);

/**
 * @brief Checks if device is in transitional state
 *
 * Transitional states indicate ongoing async operations.
 *
 * @param state Device state
 * @return true if Connecting, Authenticating, or FetchingCredentials
 */
[[nodiscard]] bool isDeviceStateTransitional(DeviceState state);

} // namespace Shared
} // namespace YubiKeyOath
