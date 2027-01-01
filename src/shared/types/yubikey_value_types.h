/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef YUBIKEY_VALUE_TYPES_H
#define YUBIKEY_VALUE_TYPES_H

#include <QString>
#include <utility>
#include <QDateTime>
#include <QDBusArgument>
#include "../utils/version.h"
#include "device_model.h"
#include "device_state.h"

namespace YubiKeyOath {
namespace Shared {

/**
 * @brief Information about a device
 */
struct DeviceInfo {
    QString deviceId;           ///< What the key tells at SELECT, as a hex string
    QString deviceName;         ///< Friendly name
    Version firmwareVersion;    ///< Firmware version (e.g., 5.4.3 or 3.4.0)
    quint32 serialNumber{0};    ///< Device serial number (0 if unavailable)
    DeviceModel model;
    QString formFactor;         ///< Human-readable form factor (e.g., "USB-A Keychain")
    DeviceState state{DeviceState::Disconnected}; ///< Device lifecycle state (Disconnected/Connecting/Authenticating/FetchingCredentials/Ready/Error)
    bool requiresPassword{false}; ///< Device requires password for OATH access
    bool hasValidPassword{false}; ///< False if the user has to enter the password
    QDateTime lastSeen;         ///< When it was last plugged in or unplugged

    [[nodiscard]] bool isConnected() const { return state != DeviceState::Disconnected; }
};

/**
 * @brief Result of generating a TOTP/HOTP code
 */
struct GenerateCodeResult {
    QString code;               ///< Generated code (6-8 digits)
    qint64 validUntil{0};       ///< Unix timestamp when code expires, 0 for HOTP
};

/**
 * @brief Result of adding a credential to YubiKey
 */
struct AddCredentialResult {
    QString status;             ///< Status: "Success", "Interactive", "Error"
    QString message;            ///< On success the name that the key has for the account, otherwise a text for the user
};

} // namespace Shared
} // namespace YubiKeyOath

// D-Bus marshaling operators
QDBusArgument &operator<<(QDBusArgument &arg, const YubiKeyOath::Shared::AddCredentialResult &result);
const QDBusArgument &operator>>(const QDBusArgument &arg, YubiKeyOath::Shared::AddCredentialResult &result);

#endif // YUBIKEY_VALUE_TYPES_H
