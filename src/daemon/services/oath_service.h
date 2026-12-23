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
    class OathActionCoordinator;
    class OathDevice;
    class PasswordService;
    class DeviceLifecycleService;
    class CredentialService;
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

    /**
     * @brief Gets action coordinator for direct action execution
     * @return Pointer to OathActionCoordinator (not owned)
     *
     * Use this for async workflows where you need to execute copy/type
     * operations after code generation is complete (e.g., from D-Bus objects).
     */
    OathActionCoordinator* getActionCoordinator() const { return m_actionCoordinator.get(); }

    /**
     * @brief Gets IDs of all currently connected devices
     * @return List of connected device IDs
     */
    QList<QString> getConnectedDeviceIds() const;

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

    /**
     * @brief Adds OATH credential to device
     * @param deviceId Device ID
     * @param name Credential name
     * @param secret Base32-encoded secret
     * @param type "TOTP" or "HOTP"
     * @param algorithm "SHA1", "SHA256", or "SHA512"
     * @param digits 6-8
     * @param period TOTP period (seconds)
     * @param counter HOTP counter
     * @param requireTouch Require physical touch
     * @return AddCredentialResult with status and message
     *
     * Returns immediately:
     * - status="Success": Credential added, message is the name that the device stores for it
     * - status="Interactive": Dialog shown asynchronously (non-blocking)
     * - status="Error": Error occurred with message
     */
    AddCredentialResult addCredential(const QString &deviceId,
                                     const QString &name,
                                     const QString &secret,
                                     const QString &type,
                                     const QString &algorithm,
                                     int digits,
                                     int period,
                                     int counter,
                                     bool requireTouch);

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

    /**
     * @brief Emitted when device connected and successfully authenticated
     * @param deviceId Device ID that was authenticated
     *
     * This signal is emitted AFTER successful authentication AND credential fetch.
     * Guarantees device is ready with valid credentials.
     */
    void deviceConnectedAndAuthenticated(const QString &deviceId);

    /// The accounts of a device could not be read, and it does not help to unplug it and plug it in again
    void deviceUnusable(const QString &deviceId, const OathError &error);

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
    std::unique_ptr<OathActionCoordinator> m_actionCoordinator;
    std::unique_ptr<PasswordService> m_passwordService;
    std::unique_ptr<DeviceLifecycleService> m_deviceLifecycleService;
    std::unique_ptr<CredentialService> m_credentialService;
};

} // namespace Daemon
} // namespace YubiKeyOath
