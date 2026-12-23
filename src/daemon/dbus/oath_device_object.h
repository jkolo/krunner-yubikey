/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QString>
#include <QDBusObjectPath>
#include <QDBusConnection>
#include <QDBusContext>
#include <QVariant>
#include <functional>
#include <memory>
#include "oath_error.h"
#include "types/oath_credential.h"
#include "types/yubikey_value_types.h"
#include "shared/types/device_model.h"
#include "shared/utils/version.h"

namespace YubiKeyOath {
namespace Daemon {

// Forward declarations
class OathService;
class OathCredentialObject;
class CredentialObjectManager;

/**
 * @brief Device D-Bus object for individual YubiKey
 *
 * D-Bus path: /pl/jkolo/yubikey/oath/devices/<deviceId>
 * Interfaces: pl.jkolo.yubikey.oath.Device, pl.jkolo.yubikey.oath.DeviceSession, Properties, Introspectable
 *
 * Represents a single YubiKey device with its methods and properties.
 * Creates and manages Credential objects for OATH credentials on this device.
 *
 * @par Two-Interface Architecture
 * This object exposes TWO D-Bus interfaces on the SAME object path:
 *
 * 1. **pl.jkolo.yubikey.oath.Device** (DeviceAdaptor.xml)
 *    - Hardware and OATH application properties (Name, FirmwareVersion, SerialNumber, DeviceModel, RequiresPassword)
 *    - OATH operations (ChangePassword, Forget, AddCredential)
 *    - What the device tells about itself can get better known every time it is plugged in
 *
 * 2. **pl.jkolo.yubikey.oath.DeviceSession** (DeviceSessionAdaptor.xml)
 *    - Runtime session state (State, StateMessage, HasValidPassword, LastSeen)
 *    - Session operations (SavePassword)
 *    - Properties are VOLATILE and change during device lifecycle
 *
 * @par Lifetime
 * Created when YubiKey is connected, destroyed when disconnected.
 * Owned by YubiKeyManagerObject.
 */
class OathDeviceObject : public QObject, protected QDBusContext
{
    Q_OBJECT
    // Note: D-Bus interfaces are handled by DeviceAdaptor and DeviceSessionAdaptor (auto-generated from XML)

    // For the adaptors. Clients learn about changes from the D-Bus signal PropertiesChanged.
    Q_PROPERTY(QString Name READ name WRITE setName)
    Q_PROPERTY(quint8 State READ state)
    Q_PROPERTY(QString StateMessage READ stateMessage)
    Q_PROPERTY(bool RequiresPassword READ requiresPassword)
    Q_PROPERTY(bool HasValidPassword READ hasValidPassword)
    Q_PROPERTY(QString FirmwareVersion READ firmwareVersionString)
    Q_PROPERTY(quint32 SerialNumber READ serialNumber)
    Q_PROPERTY(QString ID READ id CONSTANT)
    Q_PROPERTY(QString DeviceModel READ deviceModelString)
    Q_PROPERTY(quint32 DeviceModelCode READ deviceModelCode)
    Q_PROPERTY(QString FormFactor READ formFactorString)
    Q_PROPERTY(QStringList Capabilities READ capabilitiesList)
    Q_PROPERTY(qint64 LastSeen READ lastSeen)
    // Note: CredentialCount and Credentials properties removed - use Manager's GetManagedObjects() instead

public:
    /**
     * @brief Constructs Device object
     * @param deviceId Device ID (hex string)
     * @param objectPath D-Bus object path (e.g., /pl/jkolo/yubikey/oath/devices/20252879)
     * @param service Pointer to OathService
     * @param connection D-Bus connection
     * @param parent Parent QObject
     */
    explicit OathDeviceObject(QString deviceId,
                               QString objectPath,
                               OathService *service,
                               QDBusConnection connection,
                               QObject *parent = nullptr);
    ~OathDeviceObject() override;

    /**
     * @brief Registers this object on D-Bus
     * @return true on success
     */
    bool registerObject();

    /**
     * @brief Unregisters this object from D-Bus
     */
    void unregisterObject();

    /**
     * @brief Gets D-Bus object path
     * @return /pl/jkolo/yubikey/oath/devices/<serialNumber> or /pl/jkolo/yubikey/oath/devices/dev_<deviceId>
     */
    QString objectPath() const;

    // Property getters
    QString name() const;
    quint8 state() const;
    QString stateMessage() const;
    bool requiresPassword() const;
    bool hasValidPassword() const;
    QString firmwareVersionString() const;
    quint32 serialNumber() const;
    QString id() const;
    QString deviceModelString() const;
    quint32 deviceModelCode() const;
    QString formFactorString() const;
    QStringList capabilitiesList() const;
    qint64 lastSeen() const;

    // Property setters
    void setName(const QString &name);
    void setState(quint8 state, const QString &message = QString());

public Q_SLOTS:
    /**
     * @brief Uses and saves a password if the key accepts it
     * @return true, or one of the D-Bus errors of errorName()
     */
    bool SavePassword(const QString &password);

    /**
     * @param newPassword is empty to remove the password
     * @return true, or one of the D-Bus errors of errorName()
     */
    bool ChangePassword(const QString &oldPassword, const QString &newPassword);

    /**
     * @brief Forgets device - removes from database and KWallet
     */
    void Forget();

    /**
     * @brief Adds OATH credential to YubiKey
     * @param name Credential name
     * @param secret Base32-encoded secret
     * @param type "TOTP" or "HOTP"
     * @param algorithm "SHA1", "SHA256", "SHA512"
     * @param digits 6-8
     * @param period TOTP period (seconds)
     * @param counter HOTP counter
     * @param requireTouch Require physical touch
     * @return (status, pathOrMessage)
     *
     * Status: "Success" | "Interactive" | "Error"
     */
    Shared::AddCredentialResult AddCredential(const QString &name,
                                              const QString &secret,
                                              const QString &type,
                                              const QString &algorithm,
                                              int digits,
                                              int period,
                                              int counter,
                                              bool requireTouch);

Q_SIGNALS:
    // Device-specific signals
    void CredentialAdded(const QDBusObjectPath &credentialPath);
    void CredentialRemoved(const QDBusObjectPath &credentialPath);

    // Internal signals for Manager
    void credentialAdded();
    void credentialRemoved();

public:
    /**
     * @brief Gets all credential object paths
     * @return List of credential paths
     */
    QStringList credentialPaths() const;

    /**
     * @brief Updates credentials from service
     *
     * Called when credentials are refreshed.
     * Creates/removes credential objects as needed.
     * NOTE: Does NOT update cached properties (removed for minimalist architecture).
     */
    void updateCredentials();

    /**
     * @brief Connects to device and updates state
     *
     * Called when device becomes available.
     * Connects to device state signals and updates current state.
     */
    void connectToDevice();

    /// The device was unplugged. Only the credentials in the cache are left, if there is one.
    void disconnectFromDevice();

    /**
     * @brief Gets ObjectManager data for this device
     * @return Map of interface → properties
     *
     * Used by Manager's GetManagedObjects()
     */
    QVariantMap getManagedObjectData() const;

    /**
     * @brief Gets all credential objects as ObjectManager data
     * @return Map of path → (interface → properties)
     *
     * Used by Manager's GetManagedObjects()
     */
    QVariantMap getManagedCredentialObjects() const;

private:
    /// Replies to the current D-Bus call when the operation is over. It runs in a worker, because the key can take long.
    bool runPasswordOperation(const std::function<OathResult<void>()> &operation);

    void setRequiresPassword(bool requiresPassword);
    void setHasValidPassword(bool hasValidPassword);
    /// Name and everything that the key tells about itself
    void setDetails(const Shared::DeviceInfo &info);
    /// @return The D-Bus properties for setDetails()
    [[nodiscard]] QVariantMap details() const;

    /// Clients ignore the change of a property if it comes with the wrong interface
    void emitPropertiesChanged(const char *interface, const QVariantMap &properties);

    QString m_deviceId;                                 ///< Device ID
    OathService *m_service;                          ///< Business logic service (not owned)
    QDBusConnection m_connection;                       ///< D-Bus connection
    QString m_objectPath;                               ///< Our object path
    QString m_id;                                       ///< Public ID (last segment of path: serialNumber or dev_<deviceId>)
    bool m_registered = false;                                  ///< Registration state

    std::unique_ptr<CredentialObjectManager> m_credentialManager;  ///< Manages credential D-Bus objects

    // Cached properties
    QString m_name;
    quint8 m_state{0x00};  // DeviceState::Disconnected
    QString m_stateMessage;
    bool m_requiresPassword = false;
    bool m_hasValidPassword = false;
    Shared::Version m_firmwareVersion;
    quint32 m_serialNumber{0};
    Shared::DeviceModel m_model;
    QString m_formFactor;          ///< Human-readable form factor string
};

} // namespace Daemon
} // namespace YubiKeyOath
