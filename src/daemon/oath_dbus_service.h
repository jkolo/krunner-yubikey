/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>

#include <memory>

#include "actions/action_tools.h"

namespace YubiKeyOath {
namespace Shared {
class LiveSettings;
}

namespace Daemon {

class ActionController;
class KeyDialogs;
class OathDatabase;
class OathManagerObject;
class RunnerService;
class SecretStorage;

/**
 * @brief Puts the daemon together and offers it on D-Bus
 */
class OathDBusService : public QObject
{
    Q_OBJECT

public:
    OathDBusService();
    ~OathDBusService() override;
    Q_DISABLE_COPY_MOVE(OathDBusService)

    /// @return The parts of the daemon. They exist as long as this object.
    [[nodiscard]] ActionTools tools() const;

private:
    // Each of them uses some of those above it
    std::unique_ptr<Shared::LiveSettings> m_settings;
    std::unique_ptr<OathDatabase> m_database;
    std::unique_ptr<SecretStorage> m_secretStorage;
    std::unique_ptr<Notifier> m_notifier;
    std::unique_ptr<OathDeviceManager> m_devices;
    std::unique_ptr<PasswordService> m_passwords;
    std::unique_ptr<DeviceRegistry> m_registry;
    std::unique_ptr<CredentialService> m_credentials;
    std::unique_ptr<ClipboardManager> m_clipboard;
    std::unique_ptr<PortalKeyboard> m_keyboard;
    std::unique_ptr<ModifierKeys> m_modifierKeys;
    std::unique_ptr<ActionController> m_actions;
    std::unique_ptr<KeyDialogs> m_dialogs;
    std::unique_ptr<OathManagerObject> m_manager;
    std::unique_ptr<RunnerService> m_runner;
};

} // namespace Daemon
} // namespace YubiKeyOath
