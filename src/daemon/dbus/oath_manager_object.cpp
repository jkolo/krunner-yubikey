/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_manager_object.h"

#include "logging_categories.h"
#include "manageradaptor.h"  // generated from the XML file
#include "oath_device_object.h"
#include "services/device_registry.h"
#include "yubikey_oath_version.h"

#include <QDBusMetaType>

#include <memory>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {
const QString MANAGER_PATH = QStringLiteral("/pl/jkolo/yubikey/oath");
}

OathManagerObject::OathManagerObject(const ActionTools &tools, KeyDialogs &dialogs, QDBusConnection connection)
    : m_tools(tools)
    , m_dialogs(dialogs)
    , m_connection(std::move(connection))
{
    qDBusRegisterMetaType<AddCredentialResult>();
    qDBusRegisterMetaType<InterfacePropertiesMap>();
    qDBusRegisterMetaType<ManagedObjectMap>();

    new ManagerAdaptor(this);
    if (!m_connection.registerObject(MANAGER_PATH, this, QDBusConnection::ExportAdaptors | QDBusConnection::ExportAllSlots
                                                             | QDBusConnection::ExportAllSignals)) {
        qCCritical(OathDaemonLog) << "OathManagerObject: Could not register" << MANAGER_PATH << "-" << m_connection.lastError().message();
    }
    connect(m_tools.registry, &DeviceRegistry::deviceConnected, this, &OathManagerObject::onDeviceConnected);
    connect(m_tools.registry, &DeviceRegistry::deviceDisconnected, this, &OathManagerObject::onDeviceDisconnected);
    connect(m_tools.registry, &DeviceRegistry::deviceForgotten, this, &OathManagerObject::removeDevice);
    const QList<DeviceInfo> devices = m_tools.registry->devices();
    for (const DeviceInfo &device : devices) {
        addDevice(device);
    }
}

OathManagerObject::~OathManagerObject()
{
    const QStringList deviceIds = m_devices.keys();
    for (const QString &deviceId : deviceIds) {
        removeDevice(deviceId);
    }
    m_connection.unregisterObject(MANAGER_PATH);
}

QString OathManagerObject::version() const
{
    return QStringLiteral(YUBIKEY_OATH_VERSION_STRING);
}

QString OathManagerObject::publicId(const QString &deviceId, quint32 serialNumber)
{
    return serialNumber > 0 ? QString::number(serialNumber) : QStringLiteral("dev_") + deviceId;
}

ManagedObjectMap OathManagerObject::GetManagedObjects()
{
    ManagedObjectMap objects;
    for (const OathDeviceObject *const device : std::as_const(m_devices)) {
        objects.insert(QDBusObjectPath(device->objectPath()), device->interfaces());
    }
    return objects;
}

void OathManagerObject::addDevice(const DeviceInfo &info)
{
    const QString path = MANAGER_PATH + QStringLiteral("/devices/") + publicId(info.deviceId, info.serialNumber);
    auto device = std::make_unique<OathDeviceObject>(info.deviceId, path, m_tools, m_dialogs, m_connection);
    if (!device->registerObject()) {
        return;
    }
    Q_EMIT InterfacesAdded(QDBusObjectPath(path), device->interfaces());
    device->setParent(this);
    m_devices.insert(info.deviceId, device.release());
}

void OathManagerObject::onDeviceConnected(const QString &deviceId)
{
    if (OathDeviceObject *const known = m_devices.value(deviceId)) {
        known->connectToDevice();
    } else {
        addDevice(m_tools.registry->device(deviceId));
    }
}

void OathManagerObject::onDeviceDisconnected(const QString &deviceId)
{
    if (OathDeviceObject *const device = m_devices.value(deviceId)) {
        device->disconnectFromDevice();
    }
}

void OathManagerObject::removeDevice(const QString &deviceId)
{
    const OathDeviceObject *const device = m_devices.take(deviceId);
    if (!device) {
        return;
    }
    const QDBusObjectPath path(device->objectPath());
    const QStringList interfaces = device->interfaces().keys();
    delete device;
    Q_EMIT InterfacesRemoved(path, interfaces);
}

} // namespace Daemon
} // namespace YubiKeyOath
