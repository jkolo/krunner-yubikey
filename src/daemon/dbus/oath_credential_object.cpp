/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_credential_object.h"
#include "services/oath_service.h"
#include "services/code_calculation.h"
#include "services/credential_service.h"
#include "actions/action_controller.h"
#include "ui/error_text.h"
#include "logging_categories.h"
#include "credentialadaptor.h"  // Auto-generated D-Bus adaptor

#include <QDBusConnection>
#include <QDBusError>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

static constexpr const char *CREDENTIAL_INTERFACE = "pl.jkolo.yubikey.oath.Credential";

OathCredentialObject::OathCredentialObject(Shared::OathCredential credential,
                                                 QString deviceId,
                                                 OathService *service,
                                                 QDBusConnection connection,
                                                 QObject *parent)
    : QObject(parent)
    , m_credential(std::move(credential))
    , m_deviceId(std::move(deviceId))
    , m_service(service)
    , m_connection(std::move(connection))
{
    // Object path will be set by parent (YubiKeyDeviceObject)
    // For now, construct it here for logging
    // Format: /pl/jkolo/yubikey/oath/devices/<deviceId>/credentials/<credentialId>
    // credentialId is encoded by parent

    qCDebug(OathDaemonLog) << "YubiKeyCredentialObject: Constructing for credential:"
                              << m_credential.originalName << "on device:" << m_deviceId;

    // Create D-Bus adaptor for Credential interface
    // This automatically registers pl.jkolo.yubikey.oath.Credential interface
    new CredentialAdaptor(this);
    connect(m_service->actions(), &ActionController::finished, this, &OathCredentialObject::onActionFinished);
    qCDebug(OathDaemonLog) << "YubiKeyCredentialObject: CredentialAdaptor created";
}

OathCredentialObject::~OathCredentialObject()
{
    qCDebug(OathDaemonLog) << "YubiKeyCredentialObject: Destructor for credential:"
                              << m_credential.originalName;
    unregisterObject();
}

void OathCredentialObject::setObjectPath(const QString &path)
{
    if (m_registered) {
        qCWarning(OathDaemonLog) << "YubiKeyCredentialObject: Cannot change path after registration";
        return;
    }
    m_objectPath = path;
}

bool OathCredentialObject::registerObject()
{
    if (m_registered) {
        qCWarning(OathDaemonLog) << "YubiKeyCredentialObject: Already registered:"
                                    << m_credential.originalName;
        return true;
    }

    // Object path must be set by parent before calling registerObject()
    if (m_objectPath.isEmpty()) {
        qCCritical(OathDaemonLog) << "YubiKeyCredentialObject: Cannot register - no object path set";
        return false;
    }

    // Register on D-Bus using adaptor (exports interfaces defined in XML)
    // Using ExportAdaptors ensures we use the interface name from the adaptor's Q_CLASSINFO,
    // not the C++ class name
    if (!m_connection.registerObject(m_objectPath, this, QDBusConnection::ExportAdaptors)) {
        qCCritical(OathDaemonLog) << "YubiKeyCredentialObject: Failed to register at"
                                     << m_objectPath << ":" << m_connection.lastError().message();
        return false;
    }

    m_registered = true;
    qCInfo(OathDaemonLog) << "YubiKeyCredentialObject: Registered successfully:"
                             << m_credential.originalName << "at" << m_objectPath;

    return true;
}

void OathCredentialObject::unregisterObject()
{
    if (!m_registered) {
        return;
    }

    m_connection.unregisterObject(m_objectPath);
    m_registered = false;
    qCDebug(OathDaemonLog) << "YubiKeyCredentialObject: Unregistered:" << m_credential.originalName;
}

QString OathCredentialObject::objectPath() const
{
    return m_objectPath;
}

QString OathCredentialObject::fullName() const
{
    return m_credential.originalName;
}

QString OathCredentialObject::issuer() const
{
    return m_credential.issuer;
}

QString OathCredentialObject::username() const
{
    return m_credential.account;
}

bool OathCredentialObject::requiresTouch() const
{
    return m_credential.requiresTouch;
}

QString OathCredentialObject::type() const
{
    return m_credential.type == OathType::TOTP
           ? QString::fromLatin1("TOTP")
           : QString::fromLatin1("HOTP");
}

QString OathCredentialObject::algorithm() const
{
    return algorithmToString(m_credential.algorithm);
}

int OathCredentialObject::digits() const
{
    return m_credential.digits;
}

int OathCredentialObject::period() const
{
    return m_credential.period;
}

QString OathCredentialObject::deviceId() const
{
    return m_deviceId;
}

// === ASYNC API IMPLEMENTATION ===

void OathCredentialObject::GenerateCode()
{
    const std::shared_ptr<CodeCalculation> calculation = m_service->getCredentialService()->calculateCode(m_deviceId, m_credential.originalName);
    connect(calculation.get(), &CodeCalculation::finished, this, &OathCredentialObject::onCodeCalculated, Qt::UniqueConnection);
}

void OathCredentialObject::onCodeCalculated(const OathResult<GenerateCodeResult> &code)
{
    if (code) {
        Q_EMIT CodeGenerated(code->code, code->validUntil, QString());
    } else {
        Q_EMIT CodeGenerated(QString(), 0, errorText(code.error()));
    }
}

void OathCredentialObject::CopyToClipboard()
{
    m_service->actions()->start(CodeRequest::Action::Copy, m_deviceId, m_credential.originalName);
}

void OathCredentialObject::TypeCode(bool /*fallbackToCopy*/)
{
    m_service->actions()->start(CodeRequest::Action::Type, m_deviceId, m_credential.originalName);
}

void OathCredentialObject::onActionFinished(CodeRequest::Action action, const QString &deviceId, const QString &credentialName,
                                            const OathResult<void> &result)
{
    if (deviceId != m_deviceId || credentialName != m_credential.originalName) {
        return;
    }
    const QString error = result ? QString() : errorText(result.error());
    if (action == CodeRequest::Action::Copy) {
        Q_EMIT ClipboardCopied(result.has_value(), error);
    } else {
        Q_EMIT CodeTyped(result.has_value(), error);
    }
}

void OathCredentialObject::Delete()
{
    qCDebug(OathDaemonLog) << "YubiKeyCredentialObject: Delete (async) credential:"
                              << m_credential.originalName << "from device:" << m_deviceId;

    disconnect(m_pendingDeletion);
    m_pendingDeletion = connect(m_service->getCredentialService(), &CredentialService::credentialDeleted,
            this, [this](const QString &deviceId, const QString &credentialName,
                         bool success, const QString &error) {
        if (deviceId == m_deviceId && credentialName == m_credential.originalName) {
            disconnect(m_pendingDeletion);

            qCDebug(OathDaemonLog) << "YubiKeyCredentialObject: Credential deleted async:"
                                      << m_credential.originalName << "success:" << success;
            Q_EMIT Deleted(success, error);
        }
    });

    m_service->getCredentialService()->deleteCredentialAsync(m_deviceId, m_credential.originalName);
}

QVariantMap OathCredentialObject::getManagedObjectData() const
{
    QVariantMap result;

    // pl.jkolo.yubikey.oath.Credential interface properties
    QVariantMap credProps;
    credProps.insert(QLatin1String("FullName"), m_credential.originalName);
    credProps.insert(QLatin1String("Issuer"), m_credential.issuer);
    credProps.insert(QLatin1String("Username"), m_credential.account);
    credProps.insert(QLatin1String("RequiresTouch"), m_credential.requiresTouch);
    credProps.insert(QLatin1String("Type"), type());
    credProps.insert(QLatin1String("Algorithm"), algorithm());
    credProps.insert(QLatin1String("Digits"), m_credential.digits);
    credProps.insert(QLatin1String("Period"), m_credential.period);
    credProps.insert(QLatin1String("DeviceId"), m_deviceId);

    result.insert(QLatin1String(CREDENTIAL_INTERFACE), credProps);

    return result;
}

} // namespace Daemon
} // namespace YubiKeyOath
