/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Outside of the namespace for the D-Bus type system
using InterfacePropertiesMap = QMap<QString, QVariantMap>;                 // a{sa{sv}}
using ManagedObjectMap = QMap<QDBusObjectPath, InterfacePropertiesMap>;  // a{oa{sa{sv}}}

namespace YubiKeyOath {
namespace Daemon {

class OathDeviceObject;
class OathService;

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

public:
    /// @param service has to outlive this object
    OathManagerObject(OathService *service, QDBusConnection connection, QObject *parent = nullptr);
    ~OathManagerObject() override;
    Q_DISABLE_COPY_MOVE(OathManagerObject)

    bool registerObject();

    QString version() const;

    /// @return What D-Bus clients know a device by: its serial number, or "dev_" and its ID if it does not tell any
    static QString publicId(const QString &deviceId, quint32 serialNumber);

public Q_SLOTS:
    ManagedObjectMap GetManagedObjects();

Q_SIGNALS:
    void InterfacesAdded(const QDBusObjectPath &object_path, const InterfacePropertiesMap &interfaces_and_properties);
    void InterfacesRemoved(const QDBusObjectPath &object_path, const QStringList &interfaces);

private:
    void onDeviceConnected(const QString &deviceId);
    void onDeviceDisconnected(const QString &deviceId);
    void removeDevice(const QString &deviceId);

    OathService *m_service;  // Not owned
    QDBusConnection m_connection;
    bool m_registered = false;
    QMap<QString, OathDeviceObject *> m_devices;  ///< by device ID. They are children of this object.
};

} // namespace Daemon
} // namespace YubiKeyOath
