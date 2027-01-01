/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_dbus_service.h"

#include "actions/action_controller.h"
#include "actions/notifier.h"
#include "clipboard/clipboard_manager.h"
#include "config/live_settings.h"
#include "dbus/oath_manager_object.h"
#include "input/modifier_keys.h"
#include "input/portal_keyboard.h"
#include "oath/oath_device_manager.h"
#include "runner/runner_service.h"
#include "services/credential_service.h"
#include "services/device_registry.h"
#include "services/password_service.h"
#include "storage/oath_database.h"
#include "storage/secret_storage.h"
#include "ui/key_dialogs.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QTimer>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

OathDBusService::OathDBusService()
    : m_settings(std::make_unique<LiveSettings>())
    , m_database(std::make_unique<OathDatabase>())
    , m_secretStorage(std::make_unique<SecretStorage>())
    , m_notifier(std::make_unique<Notifier>(*m_settings))
    , m_devices(std::make_unique<OathDeviceManager>(*m_settings))
    , m_passwords(std::make_unique<PasswordService>(*m_devices, *m_database, *m_secretStorage))
    , m_registry(std::make_unique<DeviceRegistry>(*m_devices, *m_database, *m_passwords))
    , m_credentials(std::make_unique<CredentialService>(*m_devices, *m_registry, *m_database, *m_settings, *m_notifier))
    , m_clipboard(std::make_unique<ClipboardManager>())
    , m_keyboard(std::make_unique<PortalKeyboard>(*m_secretStorage))
    , m_modifierKeys(std::make_unique<DesktopModifierKeys>())
    , m_actions(std::make_unique<ActionController>(tools()))
    , m_dialogs(std::make_unique<KeyDialogs>(tools()))
    , m_manager(std::make_unique<OathManagerObject>(tools(), *m_dialogs, QDBusConnection::sessionBus()))
    , m_runner(std::make_unique<RunnerService>(tools(), *m_actions, *m_dialogs, QDBusConnection::sessionBus()))
{
    m_keyboard->setPersistent(m_settings->persistPortalSession());
    connect(m_settings.get(), &OathSettings::persistPortalSessionChanged, m_keyboard.get(), [this] {
        m_keyboard->setPersistent(m_settings->persistPortalSession());
    });
    // So that the first code does not take longer. But not before a key is there, because the user may have to unlock KWallet for it.
    connect(m_devices.get(), &OathDeviceManager::deviceConnected, m_keyboard.get(), [this] {
        if (m_settings->persistPortalSession()) {
            m_keyboard->prepare();
        }
    }, Qt::SingleShotConnection);

    // Later, because main() gives up if there is another daemon
    QTimer::singleShot(0, m_devices.get(), &OathDeviceManager::startMonitoring);
}

OathDBusService::~OathDBusService()
{
    m_runner.reset();
    m_manager.reset();
    // Then what the user sees, because a worker can have to wait for its key for long. Nobody uses these any more.
    m_actions.reset();
    m_notifier.reset();
    m_devices->cleanup();  // Workers use the others, so they have to finish before any of those is destroyed
    m_dialogs.reset();  // They would use the notifier if a password cannot be stored now
    QCoreApplication::sendPostedEvents(m_passwords.get());  // Passwords that a key has just accepted
}

ActionTools OathDBusService::tools() const
{
    return {
        .devices = m_devices.get(),
        .registry = m_registry.get(),
        .passwords = m_passwords.get(),
        .credentials = m_credentials.get(),
        .settings = m_settings.get(),
        .notifier = m_notifier.get(),
        .clipboard = m_clipboard.get(),
        .keyboard = m_keyboard.get(),
        .modifierKeys = m_modifierKeys.get(),
    };
}

} // namespace Daemon
} // namespace YubiKeyOath
