/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <chrono>

namespace YubiKeyOath {
namespace Shared {
class OathSettings;
}

namespace Daemon {

class ClipboardManager;
class CredentialService;
class DeviceRegistry;
class ModifierKeys;
class Notifier;
class OathDeviceManager;
class PasswordService;
class PortalKeyboard;

/// The parts of the daemon that do what the user wants. Actions, windows, searches and D-Bus objects work with them.
struct ActionTools {
    OathDeviceManager *devices = nullptr;
    DeviceRegistry *registry = nullptr;
    PasswordService *passwords = nullptr;
    CredentialService *credentials = nullptr;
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
