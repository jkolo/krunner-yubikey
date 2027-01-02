/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDBusConnection>
#include <QDBusContext>
#include <QFuture>
#include <QObject>
#include <QString>
#include <QStringList>

#include "actions/action_tools.h"
#include "oath_error.h"
#include "shared/types/managed_objects.h"
#include "types/yubikey_value_types.h"

namespace YubiKeyOath {
namespace Daemon {

class KeyDialogs;

/**
 * @brief D-Bus object of a key, from the first time that it is plugged in until the user forgets it
 *
 * It has two interfaces, whose adaptors are generated from the XML files that describe them:
 * - pl.jkolo.yubikey.oath.Device: what the key is, and what can be done with it. All of it except for the ID can get
 *   better known whenever the key is plugged in.
 * - pl.jkolo.yubikey.oath.DeviceSession: state of the connection, and the password that the daemon uses
 *
 * Owned by OathManagerObject.
 */
class OathDeviceObject : public QObject, protected QDBusContext
{
    Q_OBJECT

    // For the adaptors, which find them by their names. Clients learn about changes from the D-Bus signal PropertiesChanged.
    Q_PROPERTY(QString Name READ name WRITE setName)
    Q_PROPERTY(quint8 State READ state)
    Q_PROPERTY(QString StateMessage READ stateMessage)
    Q_PROPERTY(bool RequiresPassword READ requiresPassword)
    Q_PROPERTY(bool HasValidPassword READ hasValidPassword)
    Q_PROPERTY(QString FirmwareVersion READ firmwareVersion)
    Q_PROPERTY(quint32 SerialNumber READ serialNumber)
    Q_PROPERTY(QString ID READ id CONSTANT)
    Q_PROPERTY(QString DeviceModel READ deviceModel)
    Q_PROPERTY(quint32 DeviceModelCode READ deviceModelCode)
    Q_PROPERTY(QString IconName READ iconName)
    Q_PROPERTY(bool SupportsPassword READ supportsPassword)
    Q_PROPERTY(QString FormFactor READ formFactor)
    Q_PROPERTY(QStringList Capabilities READ capabilities)
    Q_PROPERTY(qint64 LastSeen READ lastSeen)

public:
    /**
     * @param objectPath ends with the public ID of the key, see OathManagerObject::publicId()
     * @param tools and @p dialogs have to outlive this object
     */
    OathDeviceObject(QString deviceId, QString objectPath, const ActionTools &tools, KeyDialogs &dialogs, QDBusConnection connection);
    ~OathDeviceObject() override;
    Q_DISABLE_COPY_MOVE(OathDeviceObject)

    /// @return Whether clients can see this object now
    bool registerObject();

    QString objectPath() const { return m_objectPath; }
    /// @return The D-Bus interfaces with their properties, for the ObjectManager
    [[nodiscard]] InterfacePropertiesMap interfaces() const;

    /// Follows the state of the device from now on. Does nothing if it is not plugged in.
    void connectToDevice();
    /// The device was unplugged
    void disconnectFromDevice();

    QString name() const { return m_info.deviceName; }
    void setName(const QString &name);
    quint8 state() const { return static_cast<quint8>(m_info.state); }
    QString stateMessage() const { return m_stateMessage; }
    bool requiresPassword() const { return m_info.requiresPassword; }
    bool hasValidPassword() const { return m_info.hasValidPassword; }
    QString firmwareVersion() const { return m_info.firmwareVersion.toString(); }
    quint32 serialNumber() const { return m_info.serialNumber; }
    QString id() const { return m_objectPath.section(QLatin1Char('/'), -1); }
    QString deviceModel() const { return m_info.model.name(); }
    quint32 deviceModelCode() const { return m_info.model.code(); }
    QString iconName() const { return m_info.model.iconName(); }
    bool supportsPassword() const { return m_info.model.supportsPassword(); }
    QString formFactor() const { return m_info.formFactor; }
    QStringList capabilities() const { return m_info.model.capabilities(); }
    qint64 lastSeen() const { return m_info.lastSeen.isValid() ? m_info.lastSeen.toMSecsSinceEpoch() : 0; }

public Q_SLOTS:
    // The methods of the interfaces. The XML files describe them.
    bool SavePassword(const QString &password);
    bool ChangePassword(const QString &oldPassword, const QString &newPassword);
    void Forget();
    Shared::AddCredentialResult AddCredential(const QString &name,
                                              const QString &secret,
                                              const QString &type,
                                              const QString &algorithm,
                                              int digits,
                                              int period,
                                              int counter,
                                              bool requireTouch);

private:
    /// Replies to the current D-Bus call when the password is changed or refused, also if this object is gone by then
    bool replyLater(QFuture<OathResult<void>> operation);

    void setState(Shared::DeviceState state, const QString &message = {});
    /// Tells clients which properties have changed since the last time
    void tellChanges();

    const QString m_deviceId;
    const QString m_objectPath;
    const ActionTools m_tools;
    KeyDialogs &m_dialogs;
    QDBusConnection m_connection;

    Shared::DeviceInfo m_info;
    QString m_stateMessage;
    InterfacePropertiesMap m_told;  ///< What clients know. Empty until they can see this object.
};

} // namespace Daemon
} // namespace YubiKeyOath
