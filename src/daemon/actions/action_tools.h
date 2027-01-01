/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QList>
#include <QString>

#include <chrono>

#include "types/yubikey_value_types.h"

namespace YubiKeyOath {
namespace Shared {
class OathSettings;
}

namespace Daemon {

class ClipboardManager;
class CredentialService;
class ModifierKeys;
class Notifier;
class OathDatabase;
class OathDeviceManager;
class PortalKeyboard;

/// What an action works with
struct ActionTools {
    /// @return All keys that the daemon remembers or that are plugged in
    [[nodiscard]] QList<Shared::DeviceInfo> keys() const;
    /// @return What is known of this key, even if that is nothing but a name made from its ID
    [[nodiscard]] Shared::DeviceInfo key(const QString &keyId) const;

    OathDeviceManager *devices = nullptr;
    CredentialService *credentials = nullptr;
    OathDatabase *database = nullptr;
    const Shared::OathSettings *settings = nullptr;
    Notifier *notifier = nullptr;
    ClipboardManager *clipboard = nullptr;
    PortalKeyboard *keyboard = nullptr;
    ModifierKeys *modifierKeys = nullptr;

    /// How long something else can keep the key busy. Later, nobody expects the code any more. Longer than a key waits for
    /// a touch, because another application may be waiting for one.
    std::chrono::milliseconds keyTimeout = std::chrono::seconds(20);
    /// How long KRunner can take to close and to give the focus back, once it has told us what the user has chosen
    std::chrono::milliseconds focusDelay = std::chrono::milliseconds(100);
    /// How long the user can hold keys like Shift, which a typed code must not meet
    std::chrono::milliseconds modifierKeysTimeout = std::chrono::seconds(15);
    /// How long the desktop can take to type. It may be asking the user for permission.
    std::chrono::milliseconds typingTimeout = std::chrono::seconds(30);
};

} // namespace Daemon
} // namespace YubiKeyOath
