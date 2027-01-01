/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QString>
#include <QList>
#include <QDateTime>
#include <memory>
#include "../actions/code_request.h"
#include "../oath_error.h"
#include "types/yubikey_value_types.h"
#include "types/oath_credential.h"

// Forward declarations
namespace YubiKeyOath {
namespace Shared {
    class LiveSettings;
}
namespace Daemon {
    class OathDeviceManager;
    class OathDatabase;
    class SecretStorage;
    class ActionController;
    class ClipboardManager;
    class ModifierKeys;
    class Notifier;
    class OathDevice;
    class PortalKeyboard;
    class PasswordService;
    class DeviceLifecycleService;
    class CredentialService;
    class KeyDialogs;
} // namespace Daemon
} // namespace YubiKeyOath

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

/**
 * @brief Business logic service for YubiKey operations
 *
 * Single Responsibility: Aggregate and coordinate YubiKey business logic
 * - Device management (adding, removing, naming)
 * - Credential operations (listing, generating codes)
 * - Password management (saving, loading, validation)
 * - Component lifecycle management
 *
 * This is the business logic layer, separate from D-Bus marshaling.
 * OathDBusService delegates to this class for all actual operations.
 *
 * @par Architecture
 * ```
 * OathDBusService (D-Bus layer)
 *     ↓ delegates
 * OathService (business logic) ← YOU ARE HERE
 *     ↓ uses
 * Components (DeviceManager, Database, SecretStorage...)
 * ```
 */
class OathService : public QObject
{
    Q_OBJECT

public:
    /**
     * @brief Constructs YubiKey service with all components
     * @param parent Parent QObject
     */
    explicit OathService(QObject *parent = nullptr);
    ~OathService() override;

    /**
     * @brief Lists all known YubiKey devices (connected + database)
     * @return List of device information
     *
     * Merges connected devices with database records, generating
     * default names for new devices.
     */
    QList<DeviceInfo> listDevices();
    DeviceInfo deviceInfo(const QString &deviceId);

    /// Works like CredentialService::getCredentials()
    QList<OathCredential> getCredentials(const QString &deviceId);
    QList<OathCredential> getCredentials();

    /**
     * @brief Gets device instance by ID
     * @param deviceId Device ID to retrieve
     * @return Pointer to device or nullptr if not found
     */
    OathDevice* getDevice(const QString &deviceId);

    /**
     * @brief Gets device manager instance
     * @return Pointer to OathDeviceManager (not owned)
     *
     * Used to access device manager for starting monitoring after D-Bus initialization.
     */
    OathDeviceManager* getDeviceManager() const { return m_deviceManager.get(); }

    /**
     * @brief Gets credential service for async operations
     * @return Pointer to CredentialService (not owned)
     */
    CredentialService* getCredentialService() const;

    /// @return What the actions of the user need. It is valid as long as this service.
    [[nodiscard]] ActionTools tools() const;
    /// @return What copies and types codes (not owned)
    ActionController *actions() const { return m_actions.get(); }
    /// @return What opens windows (not owned)
    KeyDialogs *dialogs() const { return m_dialogs.get(); }

    /**
     * @brief Gets last seen timestamp for device
     * @param deviceId Device ID
     * @return QDateTime timestamp (unix epoch in ms) or invalid QDateTime if device not in database
     */
    QDateTime getDeviceLastSeen(const QString &deviceId) const;

    /// Works like PasswordService::savePassword()
    [[nodiscard]] OathResult<void> savePassword(const QString &deviceId, const QString &password);

    /// Works like PasswordService::changePassword()
    [[nodiscard]] OathResult<void> changePassword(const QString &deviceId,
                                                  const QString &oldPassword,
                                                  const QString &newPassword);

    /**
     * @brief Forgets device - removes from database and memory
     * @param deviceId Device ID
     */
    void forgetDevice(const QString &deviceId);

    /**
     * @brief Sets custom name for device
     * @param deviceId Device ID
     * @param newName New name (must not be empty after trim)
     * @return true on success
     */
    bool setDeviceName(const QString &deviceId, const QString &newName);

Q_SIGNALS:
    // ========================================================================
    // INTERFACE SIGNALS (must be in same order as ICredentialUpdateNotifier)
    // ========================================================================

    /**
     * @brief Emitted when credentials are updated for a device
     * @param deviceId Device ID
     */
    void credentialsUpdated(const QString &deviceId);

    /**
     * @brief Emitted when a device is connected
     * @param deviceId Device ID
     */
    void deviceConnected(const QString &deviceId);

    // ========================================================================
    // IMPLEMENTATION-SPECIFIC SIGNALS (not in interface)
    // ========================================================================

    /**
     * @brief Emitted when a device is disconnected (physically removed)
     * @param deviceId Device ID
     *
     * Device object should remain on D-Bus with IsConnected=false
     */
    void deviceDisconnected(const QString &deviceId);

    /**
     * @brief Emitted when a device is forgotten (removed from config)
     * @param deviceId Device ID
     *
     * Device object should be completely removed from D-Bus
     */
    void deviceForgotten(const QString &deviceId);

private Q_SLOTS:
    void onCredentialCacheFetched(const QString &deviceId,
                                  const OathResult<QList<OathCredential>> &credentials);

private:
    void clearCredentialsCacheIfDisabled();
    void onCredentialsCacheSwitched();
    void rememberCredentials(const QString &deviceId, const QList<OathCredential> &credentials);
    void applyRateLimit();

    std::unique_ptr<OathDeviceManager> m_deviceManager;
    std::unique_ptr<OathDatabase> m_database;
    std::unique_ptr<SecretStorage> m_secretStorage;
    std::unique_ptr<Shared::LiveSettings> m_config;
    std::unique_ptr<Notifier> m_notifier;
    std::unique_ptr<PasswordService> m_passwordService;
    std::unique_ptr<DeviceLifecycleService> m_deviceLifecycleService;
    std::unique_ptr<CredentialService> m_credentialService;
    std::unique_ptr<ClipboardManager> m_clipboard;
    std::unique_ptr<PortalKeyboard> m_keyboard;
    std::unique_ptr<ModifierKeys> m_modifierKeys;
    std::unique_ptr<ActionController> m_actions;
    std::unique_ptr<KeyDialogs> m_dialogs;
};

} // namespace Daemon
} // namespace YubiKeyOath
