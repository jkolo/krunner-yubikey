/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_device_object.h"

#include "deviceadaptor.h"         // generated from the XML file
#include "devicesessionadaptor.h"  // this one, too
#include "logging_categories.h"
#include "oath/oath_device.h"
#include "oath/oath_device_manager.h"
#include "services/credential_service.h"
#include "services/device_registry.h"
#include "services/password_service.h"
#include "ui/error_text.h"
#include "ui/key_dialogs.h"

#include <KLocalizedString>

#include <QDBusError>
#include <QDBusMessage>
#include <QMetaClassInfo>
#include <QMetaProperty>

#include <optional>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

static const QString ERROR = QStringLiteral("Error");

OathDeviceObject::OathDeviceObject(QString deviceId, QString objectPath, const ActionTools &tools, KeyDialogs &dialogs,
                                   QDBusConnection connection)
    : m_deviceId(std::move(deviceId))
    , m_objectPath(std::move(objectPath))
    , m_tools(tools)
    , m_dialogs(dialogs)
    , m_connection(std::move(connection))
    , m_info(m_tools.registry->device(m_deviceId))
{
    new DeviceAdaptor(this);
    new DeviceSessionAdaptor(this);
    connectToDevice();
}

OathDeviceObject::~OathDeviceObject()
{
    if (!m_told.isEmpty()) {  // or else the path belongs to another object
        m_connection.unregisterObject(m_objectPath);
    }
}

bool OathDeviceObject::registerObject()
{
    if (!m_connection.registerObject(m_objectPath, this, QDBusConnection::ExportAdaptors)) {
        qCCritical(OathDaemonLog) << "OathDeviceObject: Could not register" << m_objectPath << "-" << m_connection.lastError().message();
        return false;
    }
    m_told = interfaces();
    return true;
}

InterfacePropertiesMap OathDeviceObject::interfaces() const
{
    InterfacePropertiesMap interfaces;
    const auto adaptors = findChildren<QDBusAbstractAdaptor *>(Qt::FindDirectChildrenOnly);
    for (const QDBusAbstractAdaptor *const adaptor : adaptors) {
        const QMetaObject &type = *adaptor->metaObject();
        QVariantMap &properties = interfaces[QString::fromLatin1(type.classInfo(type.indexOfClassInfo("D-Bus Interface")).value())];
        for (int i = type.propertyOffset(); i < type.propertyCount(); ++i) {
            properties.insert(QString::fromLatin1(type.property(i).name()), type.property(i).read(adaptor));
        }
    }
    return interfaces;
}

void OathDeviceObject::connectToDevice()
{
    const OathDevice *const device = m_tools.devices->getDevice(m_deviceId);
    if (!device) {
        return;
    }

    const Shared::DeviceInfo info = m_tools.registry->device(m_deviceId);
    m_info.deviceName = info.deviceName;
    m_info.firmwareVersion = info.firmwareVersion;
    m_info.serialNumber = info.serialNumber;
    m_info.model = info.model;
    m_info.formFactor = info.formFactor;
    m_info.lastSeen = info.lastSeen;
    tellChanges();  // before the state changes, because clients then look at the time, too

    const auto update = [this, device] {
        // The signals come from a worker, so the key can be unplugged by now
        if (m_tools.devices->getDevice(m_deviceId) == device) {
            const std::optional<OathError> error = device->lastError();
            m_info.requiresPassword = device->requiresPassword();
            m_info.hasValidPassword = device->hasValidPassword();
            tellChanges();
            setState(device->state(), error ? errorText(*error) : QString());
        }
    };
    disconnect(device, nullptr, this, nullptr);  // This may be the same device as the last time
    connect(device, &OathDevice::passwordStateChanged, this, update);
    connect(device, &OathDevice::stateChanged, this, update);
    update();
}

void OathDeviceObject::disconnectFromDevice()
{
    m_info.lastSeen = m_tools.registry->device(m_deviceId).lastSeen;
    tellChanges();
    setState(Shared::DeviceState::Disconnected);
    m_info.hasValidPassword = true;  // It can be another one when the device comes back
    tellChanges();
}

void OathDeviceObject::setName(const QString &name)
{
    const QString newName = name.trimmed();
    if (newName == m_info.deviceName) {
        return;
    }
    if (!m_tools.registry->rename(m_deviceId, newName)) {
        qCWarning(OathDaemonLog) << "OathDeviceObject: Could not rename device" << m_deviceId;
        return;
    }
    m_info.deviceName = newName;
    tellChanges();
}

void OathDeviceObject::setState(Shared::DeviceState state, const QString &message)
{
    m_info.state = state;
    m_stateMessage = message;
    tellChanges();
}

void OathDeviceObject::tellChanges()
{
    if (m_told.isEmpty()) {
        return;
    }
    const InterfacePropertiesMap before = std::exchange(m_told, interfaces());
    for (const auto &[interface, properties] : std::as_const(m_told).asKeyValueRange()) {
        const QVariantMap known = before.value(interface);
        QVariantMap changed = properties;
        changed.removeIf([&known](const auto &property) { return known.value(property.key()) == property.value(); });
        if (changed.isEmpty()) {
            continue;
        }
        QDBusMessage signal = QDBusMessage::createSignal(m_objectPath, QStringLiteral("org.freedesktop.DBus.Properties"),
                                                         QStringLiteral("PropertiesChanged"));
        signal << interface << changed << QStringList();
        if (!m_connection.send(signal)) {
            qCWarning(OathDaemonLog) << "OathDeviceObject: Could not tell about changes of" << changed.keys() << "at" << m_objectPath;
        }
    }
}

bool OathDeviceObject::SavePassword(const QString &password)
{
    return replyLater(m_tools.passwords->savePassword(m_deviceId, password));
}

bool OathDeviceObject::ChangePassword(const QString &oldPassword, const QString &newPassword)
{
    return replyLater(m_tools.passwords->changePassword(m_deviceId, oldPassword, newPassword));
}

bool OathDeviceObject::replyLater(QFuture<OathResult<void>> operation)
{
    setDelayedReply(true);
    operation.then([request = message(), client = connection()](const OathResult<void> &done) {
        if (done) {
            client.send(request.createReply(true));
            return;
        }
        const QString text = done.error().kind == OathError::Kind::NotSupported
            ? i18n("The device does not support OATH passwords") : errorText(done.error());
        client.send(request.createErrorReply(errorName(done.error()), text));
    });
    return {};  // ignored, because the reply is delayed
}

void OathDeviceObject::Forget()
{
    m_tools.registry->forget(m_deviceId);
    // OathManagerObject has deleted this object by now
}

Shared::AddCredentialResult OathDeviceObject::AddCredential(const QString &name,
                                                            const QString &secret,
                                                            const QString &type,
                                                            const QString &algorithm,
                                                            int digits,
                                                            int period,
                                                            int counter,
                                                            bool requireTouch)
{
    const QString typeName = type.isEmpty() ? QStringLiteral("TOTP") : type.toUpper();
    if (typeName != QLatin1StringView("TOTP") && typeName != QLatin1StringView("HOTP")) {
        return {.status = ERROR, .message = i18n("Invalid credential type (must be TOTP or HOTP)")};
    }
    const auto knownAlgorithm = algorithmFromString(algorithm.isEmpty() ? QStringLiteral("SHA1") : algorithm);
    if (!knownAlgorithm) {
        return {.status = ERROR, .message = knownAlgorithm.error()};
    }
    const OathCredentialData account{
        .name = name,
        .issuer = name.section(QLatin1Char(':'), 0, 0),
        .account = name.section(QLatin1Char(':'), 1),
        .secret = secret,
        .type = typeName == QLatin1StringView("HOTP") ? OathType::HOTP : OathType::TOTP,
        .algorithm = *knownAlgorithm,
        .digits = digits > 0 ? digits : 6,
        .period = period > 0 ? period : 30,
        .counter = counter > 0 ? static_cast<quint32>(counter) : 0,
        .requireTouch = requireTouch,
    };
    if (name.isEmpty() || secret.isEmpty()) {
        m_dialogs.addAccount(m_deviceId, account, QString());
        return {.status = QStringLiteral("Interactive"), .message = i18n("Showing credential dialog")};
    }
    if (const QString problem = account.validate(); !problem.isEmpty()) {
        return {.status = ERROR, .message = problem};
    }

    setDelayedReply(true);
    m_tools.credentials->addCredential(m_deviceId, account, OathDevice::IfExists::Overwrite)
        .then([request = message(), client = connection()](const OathResult<QString> &added) {
            const AddCredentialResult result = added ? AddCredentialResult(QStringLiteral("Success"), *added)
                                                     : AddCredentialResult(ERROR, errorText(added.error()));
            client.send(request.createReply(QVariant::fromValue(result)));
        });
    return {};  // ignored, because the reply is delayed
}

} // namespace Daemon
} // namespace YubiKeyOath
