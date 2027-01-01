/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "actions/action_tools.h"
#include "shared/types/managed_objects.h"
#include "shared/types/yubikey_value_types.h"

#include <QDBusConnection>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

namespace YubiKeyOath {
namespace Daemon {

class OathDeviceObject;
class KeyDialogs;

/**
 * @brief Root of our D-Bus objects, which tells clients what keys there are
 *
 * D-Bus path: /pl/jkolo/yubikey/oath
 * Interfaces: pl.jkolo.yubikey.oath.Manager, org.freedesktop.DBus.ObjectManager
 *
 * It has an object at devices/<publicId()> for every key that the daemon knows, whether it is plugged in or not.
 */
class OathManagerObject : public QObject
{
    Q_OBJECT
    // For the slots and signals of this class. ManagerAdaptor has the other interface.
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.DBus.ObjectManager")
    Q_PROPERTY(QString Version READ version CONSTANT)
    Q_PROPERTY(quint32 ApiVersion READ apiVersion CONSTANT)

public:
    /// @param tools and @p dialogs have to outlive this object
    OathManagerObject(const ActionTools &tools, KeyDialogs &dialogs, QDBusConnection connection);
    ~OathManagerObject() override;
    Q_DISABLE_COPY_MOVE(OathManagerObject)

    QString version() const;
    /// See the XML file
    quint32 apiVersion() const { return 1; }

    /// @return What D-Bus clients know a device by: its serial number, or "dev_" and its ID if it does not tell any
    static QString publicId(const QString &deviceId, quint32 serialNumber);

public Q_SLOTS:
    ManagedObjectMap GetManagedObjects();

Q_SIGNALS:
    void InterfacesAdded(const QDBusObjectPath &object_path, const InterfacePropertiesMap &interfaces_and_properties);
    void InterfacesRemoved(const QDBusObjectPath &object_path, const QStringList &interfaces);

private:
    void addDevice(const Shared::DeviceInfo &info);
    void onDeviceConnected(const QString &deviceId);
    void onDeviceDisconnected(const QString &deviceId);
    void removeDevice(const QString &deviceId);

    const ActionTools m_tools;
    KeyDialogs &m_dialogs;
    QDBusConnection m_connection;
    QMap<QString, OathDeviceObject *> m_devices;  ///< by device ID. They are children of this object.
};

} // namespace Daemon
} // namespace YubiKeyOath
