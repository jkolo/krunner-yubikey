/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OATH_DEVICE_PROXY_H
#define OATH_DEVICE_PROXY_H

#include <QObject>
#include <QString>
#include <QHash>
#include <QDateTime>
#include "types/yubikey_value_types.h"
#include "types/device_state.h"

// Forward declarations
class QDBusInterface;
class QDBusObjectPath;

namespace YubiKeyOath {
namespace Shared {

class OathDeviceSessionProxy; // Forward declaration

/**
 * @brief Proxy for a single device
 *
 * This class represents a D-Bus object at path:
 * /pl/jkolo/yubikey/oath/devices/<deviceId>
 *
 * Interface: pl.jkolo.yubikey.oath.Device
 *
 * Single Responsibility: Proxy for device D-Bus object
 * - Caches device properties (some mutable: Name, IsConnected, etc.)
 * - Provides methods: ChangePassword, Forget
 * - Converts to DeviceInfo value type
 * - Emits signals on property changes
 *
 * Architecture:
 * ```
 * OathManagerProxy (singleton)
 *     ↓ owns
 * OathDeviceProxy (per device) ← YOU ARE HERE
 * ```
 */
class OathDeviceProxy : public QObject
{
    Q_OBJECT

public:
    /**
     * @brief Constructs device proxy from D-Bus object path and properties
     * @param objectPath D-Bus object path (e.g. /pl/jkolo/yubikey/oath/devices/<deviceId>)
     * @param deviceProperties Property map from GetManagedObjects() for pl.jkolo.yubikey.oath.Device interface
     * @param parent Parent object (typically OathManagerProxy)
     *
     * Properties are cached on construction.
     * Creates QDBusInterface for method calls and property monitoring.
     */
    explicit OathDeviceProxy(const QString &objectPath,
                              const QVariantMap &deviceProperties,
                              QObject *parent = nullptr);

    ~OathDeviceProxy() override;

    // ========== Cached Properties ==========

    [[nodiscard]] QString objectPath() const { return m_objectPath; }
    [[nodiscard]] QString deviceId() const { return m_deviceId; } // const property - hex device ID
    [[nodiscard]] QString name() const { return m_name; } // writable property
    [[nodiscard]] quint32 serialNumber() const { return m_serialNumber; }
    [[nodiscard]] DeviceModel deviceModel() const { return m_deviceModel; }
    [[nodiscard]] QString formFactor() const { return m_formFactor; } // human-readable
    [[nodiscard]] bool requiresPassword() const { return m_requiresPassword; }

    // Note: isConnected(), hasValidPassword(), lastSeen(), state(), stateMessage() moved to OathDeviceSessionProxy

    // ========== D-Bus Methods ==========
    // Note: SavePassword() moved to OathDeviceSessionProxy

    /**
     * @brief Changes device password
     * @param oldPassword Current password
     * @param newPassword New password
     * @param errorMessage Tells the user what went wrong
     * @return Whether the device has the new password. If it could not be saved, there is an error message as well.
     *
     * Synchronous D-Bus call to ChangePassword().
     * Updates YubiKey password and KWallet entry.
     */
    bool changePassword(const QString &oldPassword, const QString &newPassword);
    bool changePassword(const QString &oldPassword, const QString &newPassword, QString &errorMessage);

    /**
     * @brief Forgets device - removes from database and KWallet
     *
     * Synchronous D-Bus call to Forget().
     * After successful forget, this proxy becomes invalid.
     * Parent ManagerProxy will emit deviceDisconnected signal.
     */
    void forget();

    /**
     * @brief Sets device name
     * @param newName New friendly name for device
     * @return true on success, false on failure
     *
     * name() changes as soon as the daemon tells about it.
     */
    bool setName(const QString &newName);

    // ========== Value Type Conversion ==========

    /**
     * @brief Converts to DeviceInfo value type
     * @param session Optional session proxy for populating session properties (state, hasValidPassword, lastSeen)
     * @return DeviceInfo structure for D-Bus marshaling or display
     */
    DeviceInfo toDeviceInfo(const OathDeviceSessionProxy *session = nullptr) const;

Q_SIGNALS:
    /// The device has a new name, or it has told more about itself than before
    void detailsChanged();

    /**
     * @brief Emitted when requiresPassword property changes
     * @param requiresPassword New requiresPassword state
     */
    void requiresPasswordChanged(bool requiresPassword);

    // Note: hasValidPasswordChanged(), stateChanged(), stateMessageChanged() moved to OathDeviceSessionProxy

private Q_SLOTS:
    void onPropertiesChanged(const QString &interfaceName,
                            const QVariantMap &changedProperties,
                            const QStringList &invalidatedProperties);

private:
    void connectToSignals();
    /// Takes over what the device tells about itself, and its name
    /// @return Whether there was anything
    bool readDetails(const QVariantMap &properties);

    QString m_objectPath;
    QDBusInterface *m_interface = nullptr;

    // Cached properties
    QString m_deviceId; // const - hex device ID from D-Bus
    QString m_name; // writable
    Version m_firmwareVersion;
    quint32 m_serialNumber{0};
    DeviceModel m_deviceModel;
    QString m_formFactor; // human-readable form factor string
    bool m_requiresPassword = false;
    // Note: m_hasValidPassword, m_lastSeen, m_state, m_stateMessage moved to OathDeviceSessionProxy

    static constexpr const char *SERVICE_NAME = "pl.jkolo.yubikey.oath.daemon";
    static constexpr const char *INTERFACE_NAME = "pl.jkolo.yubikey.oath.Device";
    static constexpr const char *PROPERTIES_INTERFACE = "org.freedesktop.DBus.Properties";
};

} // namespace Shared
} // namespace YubiKeyOath

#endif // OATH_DEVICE_PROXY_H
