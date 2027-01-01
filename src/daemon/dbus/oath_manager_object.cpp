/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_manager_object.h"

#include "logging_categories.h"
#include "manageradaptor.h"  // generated from the XML file
#include "oath_device_object.h"
#include "services/oath_service.h"
#include "yubikey_oath_version.h"

#include <memory>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

namespace {
const QString MANAGER_PATH = QStringLiteral("/pl/jkolo/yubikey/oath");
}

OathManagerObject::OathManagerObject(OathService *service, QDBusConnection connection, QObject *parent)
    : QObject(parent)
    , m_service(service)
    , m_connection(std::move(connection))
{
    new ManagerAdaptor(this);
    connect(m_service, &OathService::deviceConnected, this, &OathManagerObject::onDeviceConnected);
    connect(m_service, &OathService::deviceDisconnected, this, &OathManagerObject::onDeviceDisconnected);
    connect(m_service, &OathService::deviceForgotten, this, &OathManagerObject::removeDevice);
}

OathManagerObject::~OathManagerObject()
{
    const QStringList deviceIds = m_devices.keys();
    for (const QString &deviceId : deviceIds) {
        removeDevice(deviceId);
    }
    if (m_registered) {
        m_connection.unregisterObject(MANAGER_PATH);
    }
}

bool OathManagerObject::registerObject()
{
    m_registered = m_connection.registerObject(MANAGER_PATH, this, QDBusConnection::ExportAdaptors | QDBusConnection::ExportAllSlots
                                                                       | QDBusConnection::ExportAllSignals);
    if (!m_registered) {
        qCCritical(OathDaemonLog) << "OathManagerObject: Could not register" << MANAGER_PATH << "-" << m_connection.lastError().message();
    }
    return m_registered;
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

void OathManagerObject::onDeviceConnected(const QString &deviceId)
{
    if (OathDeviceObject *const known = m_devices.value(deviceId)) {
        known->connectToDevice();
        return;
    }
    const QString path = MANAGER_PATH + QStringLiteral("/devices/") + publicId(deviceId, m_service->deviceInfo(deviceId).serialNumber);
    auto device = std::make_unique<OathDeviceObject>(deviceId, path, m_service, m_connection);
    if (!device->registerObject()) {
        return;
    }
    Q_EMIT InterfacesAdded(QDBusObjectPath(path), device->interfaces());
    device->setParent(this);
    m_devices.insert(deviceId, device.release());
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
