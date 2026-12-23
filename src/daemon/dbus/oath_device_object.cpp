/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_device_object.h"
#include "credential_object_manager.h"
#include "oath_credential_object.h"
#include "services/credential_service.h"
#include "services/oath_service.h"
#include "oath/oath_device.h"
#include "../infrastructure/pcsc_worker_pool.h" // off-thread PC/SC for password ops (TASK-031)
#include "../ui/error_text.h"
#include "types/device_state.h"
#include "utils/credential_id_encoder.h"
#include "logging_categories.h"
#include "deviceadaptor.h"         // Auto-generated D-Bus adaptor for Device interface
#include "devicesessionadaptor.h"  // Auto-generated D-Bus adaptor for DeviceSession interface

#include <KLocalizedString>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QMetaObject>
#include <QPointer>
#include <memory>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

static constexpr const char *DEVICE_INTERFACE = "pl.jkolo.yubikey.oath.Device";
static constexpr const char *DEVICE_SESSION_INTERFACE = "pl.jkolo.yubikey.oath.DeviceSession";

OathDeviceObject::OathDeviceObject(QString deviceId,
                                         QString objectPath,
                                         OathService *service,
                                         QDBusConnection connection,
                                         QObject *parent)
    : QObject(parent)
    , m_deviceId(std::move(deviceId))
    , m_service(service)
    , m_connection(std::move(connection))
    , m_objectPath(std::move(objectPath))
    , m_id(m_objectPath.section(QLatin1Char('/'), -1))  // Extract last segment of path
{
    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: Constructing for device:" << m_deviceId
                              << "at path:" << m_objectPath;

    // Create D-Bus adaptors for Device and DeviceSession interfaces
    // These automatically register pl.jkolo.yubikey.oath.Device and pl.jkolo.yubikey.oath.DeviceSession
    new DeviceAdaptor(this);
    new DeviceSessionAdaptor(this);
    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: DeviceAdaptor and DeviceSessionAdaptor created";

    const Shared::DeviceInfo info = m_service->deviceInfo(m_deviceId);
    m_requiresPassword = info.requiresPassword;
    m_hasValidPassword = info.hasValidPassword;
    setDetails(info);

    // Create credential object manager
    m_credentialManager = std::make_unique<CredentialObjectManager>(
        m_deviceId, m_objectPath, m_service, m_connection, this);

    // Connect credential manager signals to D-Bus signals
    connect(m_credentialManager.get(), &CredentialObjectManager::credentialAdded,
            this, [this](const QString &path) {
                Q_EMIT CredentialAdded(QDBusObjectPath(path));
                Q_EMIT credentialAdded();
            });
    connect(m_credentialManager.get(), &CredentialObjectManager::credentialRemoved,
            this, [this](const QString &path) {
                Q_EMIT CredentialRemoved(QDBusObjectPath(path));
                Q_EMIT credentialRemoved();
            });

    // Connect to service signals for credential updates
    connect(m_service, &OathService::credentialsUpdated,
            this, [this](const QString &deviceId) {
                if (deviceId == m_deviceId) {
                    m_credentialManager->updateCredentials();
                }
            });

    if (m_service->getDevice(m_deviceId)) {
        connectToDevice();
    }
}

OathDeviceObject::~OathDeviceObject()
{
    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: Destructor for device:" << m_deviceId;
    unregisterObject();
}

bool OathDeviceObject::registerObject()
{
    if (m_registered) {
        qCWarning(OathDaemonLog) << "YubiKeyDeviceObject: Already registered:" << m_deviceId;
        return true;
    }

    // Register on D-Bus using adaptor (exports interfaces defined in XML)
    // Using ExportAdaptors ensures we use the interface name from the adaptor's Q_CLASSINFO,
    // not the C++ class name
    if (!m_connection.registerObject(m_objectPath, this, QDBusConnection::ExportAdaptors)) {
        qCCritical(OathDaemonLog) << "YubiKeyDeviceObject: Failed to register at"
                                     << m_objectPath << ":" << m_connection.lastError().message();
        return false;
    }

    m_registered = true;
    qCInfo(OathDaemonLog) << "YubiKeyDeviceObject: Registered successfully:" << m_deviceId
                             << "at" << m_objectPath;

    // Load initial credentials
    updateCredentials();

    return true;
}

void OathDeviceObject::unregisterObject()
{
    if (!m_registered) {
        return;
    }

    // Remove all credential objects first (manager handles cleanup)
    m_credentialManager->removeAllCredentials();

    m_connection.unregisterObject(m_objectPath);
    m_registered = false;
    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: Unregistered:" << m_deviceId;
}

QString OathDeviceObject::objectPath() const
{
    return m_objectPath;
}

QString OathDeviceObject::name() const
{
    return m_name;
}

quint8 OathDeviceObject::state() const
{
    return m_state;
}

QString OathDeviceObject::stateMessage() const
{
    return m_stateMessage;
}

bool OathDeviceObject::requiresPassword() const
{
    return m_requiresPassword;
}

bool OathDeviceObject::hasValidPassword() const
{
    return m_hasValidPassword;
}

QString OathDeviceObject::firmwareVersionString() const
{
    return m_firmwareVersion.toString();
}

quint32 OathDeviceObject::serialNumber() const
{
    return m_serialNumber;
}

QString OathDeviceObject::id() const
{
    return m_id;
}

QString OathDeviceObject::deviceModelString() const
{
    return m_model.name();
}

quint32 OathDeviceObject::deviceModelCode() const
{
    return m_model.code();
}

QString OathDeviceObject::formFactorString() const
{
    return m_formFactor;
}

QStringList OathDeviceObject::capabilitiesList() const
{
    return m_model.capabilities();
}

qint64 OathDeviceObject::lastSeen() const
{
    const QDateTime lastSeenDateTime = m_service->getDeviceLastSeen(m_deviceId);
    if (lastSeenDateTime.isValid()) {
        return lastSeenDateTime.toMSecsSinceEpoch();
    }
    return 0; // Return 0 if device not in database or invalid timestamp
}

void OathDeviceObject::setName(const QString &name)
{
    const QString newName = name.trimmed();
    if (newName == m_name) {
        return;
    }
    if (!m_service->setDeviceName(m_deviceId, newName)) {
        qCWarning(OathDaemonLog) << "YubiKeyDeviceObject: Failed to set name for device:" << m_deviceId;
        return;
    }
    m_name = newName;
    emitPropertiesChanged(DEVICE_INTERFACE, {{QStringLiteral("Name"), m_name}});
}

void OathDeviceObject::setDetails(const Shared::DeviceInfo &info)
{
    const QVariantMap before = details();
    m_name = info.deviceName;
    m_firmwareVersion = info.firmwareVersion;
    m_serialNumber = info.serialNumber;
    m_model = info.model;
    m_formFactor = info.formFactor;

    QVariantMap changed = details();
    changed.removeIf([&before](const auto &property) { return before.value(property.key()) == property.value(); });
    emitPropertiesChanged(DEVICE_INTERFACE, changed);
}

void OathDeviceObject::setState(quint8 state, const QString &message)
{
    QVariantMap changed;
    if (m_state != state) {
        m_state = state;
        changed.insert(QStringLiteral("State"), m_state);
    }
    if (m_stateMessage != message) {
        m_stateMessage = message;
        changed.insert(QStringLiteral("StateMessage"), m_stateMessage);
    }
    emitPropertiesChanged(DEVICE_SESSION_INTERFACE, changed);
}

void OathDeviceObject::setRequiresPassword(bool requiresPassword)
{
    if (m_requiresPassword != requiresPassword) {
        m_requiresPassword = requiresPassword;
        emitPropertiesChanged(DEVICE_INTERFACE, {{QStringLiteral("RequiresPassword"), m_requiresPassword}});
    }
}

void OathDeviceObject::setHasValidPassword(bool hasValidPassword)
{
    if (m_hasValidPassword != hasValidPassword) {
        m_hasValidPassword = hasValidPassword;
        emitPropertiesChanged(DEVICE_SESSION_INTERFACE, {{QStringLiteral("HasValidPassword"), m_hasValidPassword}});
    }
}

bool OathDeviceObject::SavePassword(const QString &password)
{
    return runPasswordOperation([service = m_service, deviceId = m_deviceId, password] {
        return service->savePassword(deviceId, password);
    });
}

bool OathDeviceObject::ChangePassword(const QString &oldPassword, const QString &newPassword)
{
    return runPasswordOperation([service = m_service, deviceId = m_deviceId, oldPassword, newPassword] {
        return service->changePassword(deviceId, oldPassword, newPassword);
    });
}

bool OathDeviceObject::runPasswordOperation(const std::function<OathResult<void>()> &operation)
{
    setDelayedReply(true);
    PcscWorkerPool::instance().submit(m_deviceId, [operation, request = message(), client = connection()] {
        const OathResult<void> done = operation();
        if (done) {
            client.send(request.createReply(true));
            return;
        }
        const QString text = done.error().kind == OathError::Kind::NotSupported
            ? i18n("The device does not support OATH passwords") : errorText(done.error());
        client.send(request.createErrorReply(errorName(done.error()), text));
    }, PcscOperationPriority::UserInteraction);
    return {};  // ignored, because the reply is delayed
}

void OathDeviceObject::Forget()
{
    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: Forget device:" << m_deviceId;

    m_service->forgetDevice(m_deviceId);

    // Note: The device object will be removed by Manager when deviceDisconnected signal is emitted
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
    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: AddCredential for device:" << m_deviceId
                              << "name:" << name;

    // Without a name or secret the service opens a dialog. Widgets only work on the GUI thread, so
    // this must not go to the worker pool. It needs no lease either: the dialog itself waits for a
    // device that is offline.
    if (CredentialService::needsInteractiveMode(m_deviceId, name, secret)) {
        return m_service->addCredential(m_deviceId, name, secret, type, algorithm,
                                        digits, period, counter, requireTouch);
    }

    if (!m_service->getDevice(m_deviceId)) {
        qCWarning(OathDaemonLog) << "YubiKeyDeviceObject: AddCredential - device unavailable:" << m_deviceId;
        return {.status = QStringLiteral("Error"), .message = errorText({.kind = OathError::Kind::CardGone})};
    }

    const QDBusMessage replyMsg = message().createReply();
    setDelayedReply(true);
    const QDBusConnection conn = connection();
    OathService *const service = m_service;
    const QString deviceId = m_deviceId;
    const QString objectPath = m_objectPath;

    PcscWorkerPool::instance().submit(deviceId,
        [conn, replyMsg, name, secret, type, algorithm, digits, period, counter,
         requireTouch, service, deviceId, objectPath] {
            const auto result = service->addCredential(deviceId, name, secret, type, algorithm,
                                                       digits, period, counter, requireTouch);
            // On success, result.message holds the name of the new credential — build the object path.
            Shared::AddCredentialResult finalResult = result;
            if (result.status == QLatin1String("Success")) {
                const QString credId = CredentialIdEncoder::encode(result.message);
                finalResult.message = QStringLiteral("%1/credentials/%2").arg(objectPath, credId);
            }
            QDBusMessage r = replyMsg;
            r << QVariant::fromValue(finalResult);
            conn.send(r);
            qCInfo(OathDaemonLog) << "YubiKeyDeviceObject: AddCredential completed for" << deviceId
                                  << "status:" << finalResult.status;
        },
        PcscOperationPriority::UserInteraction);

    return {};  // ignored — reply is delayed
}

QStringList OathDeviceObject::credentialPaths() const
{
    return m_credentialManager->credentialPaths();
}

void OathDeviceObject::updateCredentials()
{
    m_credentialManager->updateCredentials();
}

void OathDeviceObject::connectToDevice()
{
    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: Connecting to device:" << m_deviceId;

    const auto *device = m_service->getDevice(m_deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "YubiKeyDeviceObject: Device not available:" << m_deviceId;
        // Set disconnected state
        setState(static_cast<quint8>(Shared::DeviceState::Disconnected), QString());
        return;
    }

    setDetails(m_service->deviceInfo(m_deviceId));

    // Disconnect any previous connections to avoid duplicates
    // (Qt's connect with lambda creates new connection each time)
    disconnect(device, nullptr, this, nullptr);

    const auto update = [this, device] {
        // The signals come from a worker, so the key can be unplugged by now
        if (m_service->getDevice(m_deviceId) == device) {
            const std::optional<OathError> error = device->lastError();
            setRequiresPassword(device->requiresPassword());
            setHasValidPassword(device->hasValidPassword());
            setState(static_cast<quint8>(device->state()), error ? errorText(*error) : QString());
        }
    };
    connect(device, &OathDevice::passwordStateChanged, this, update);
    connect(device, &OathDevice::stateChanged, this, update);
    update();

    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: Connected to device:" << m_deviceId
                              << "state:" << static_cast<int>(device->state());
}

void OathDeviceObject::disconnectFromDevice()
{
    setState(static_cast<quint8>(Shared::DeviceState::Disconnected), QString());
    setHasValidPassword(true);  // It can be another one when the device comes back
    updateCredentials();
}

QVariantMap OathDeviceObject::details() const
{
    return {
        {QStringLiteral("Name"), m_name},
        {QStringLiteral("FirmwareVersion"), m_firmwareVersion.toString()},
        {QStringLiteral("SerialNumber"), m_serialNumber},
        {QStringLiteral("DeviceModel"), deviceModelString()},
        {QStringLiteral("DeviceModelCode"), deviceModelCode()},
        {QStringLiteral("FormFactor"), formFactorString()},
        {QStringLiteral("Capabilities"), capabilitiesList()},
    };
}

QVariantMap OathDeviceObject::getManagedObjectData() const
{
    QVariantMap result;

    // pl.jkolo.yubikey.oath.Device interface properties (hardware + OATH application)
    QVariantMap deviceProps = details();
    deviceProps.insert(QLatin1String("ID"), m_id);
    deviceProps.insert(QLatin1String("RequiresPassword"), m_requiresPassword);

    result.insert(QLatin1String(DEVICE_INTERFACE), deviceProps);

    // pl.jkolo.yubikey.oath.DeviceSession interface properties (connection state)
    QVariantMap sessionProps;
    sessionProps.insert(QLatin1String("State"), m_state);
    sessionProps.insert(QLatin1String("StateMessage"), m_stateMessage);
    sessionProps.insert(QLatin1String("HasValidPassword"), m_hasValidPassword);
    sessionProps.insert(QLatin1String("LastSeen"), lastSeen());

    result.insert(QLatin1String(DEVICE_SESSION_INTERFACE), sessionProps);

    return result;
}

QVariantMap OathDeviceObject::getManagedCredentialObjects() const
{
    return m_credentialManager->getManagedObjects();
}

void OathDeviceObject::emitPropertiesChanged(const char *interface, const QVariantMap &properties)
{
    if (!m_registered || properties.isEmpty()) {
        return;
    }
    QDBusMessage signal = QDBusMessage::createSignal(m_objectPath, QStringLiteral("org.freedesktop.DBus.Properties"),
                                                     QStringLiteral("PropertiesChanged"));
    signal << QString::fromLatin1(interface) << properties << QStringList();
    if (!m_connection.send(signal)) {
        qCWarning(OathDaemonLog) << "YubiKeyDeviceObject: Could not tell about changes of" << properties.keys() << "at" << m_objectPath;
        return;
    }
    qCDebug(OathDaemonLog) << "YubiKeyDeviceObject: Changed" << properties.keys() << "at" << m_objectPath;
}

} // namespace Daemon
} // namespace YubiKeyOath
