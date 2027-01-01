/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_service.h"
#include "password_service.h"
#include "device_lifecycle_service.h"
#include "credential_service.h"
#include "../oath/oath_device_manager.h"
#include "../storage/oath_database.h"
#include "../storage/secret_storage.h"
#include "config/live_settings.h"
#include "../actions/action_controller.h"
#include "../actions/notifier.h"
#include "../clipboard/clipboard_manager.h"
#include "../input/modifier_keys.h"
#include "../input/portal_keyboard.h"
#include "../logging_categories.h"

#include <QCoreApplication>
#include <QTimer>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

OathService::OathService(QObject *parent)
    : QObject(parent)
    , m_deviceManager(std::make_unique<OathDeviceManager>(nullptr))
    , m_database(std::make_unique<OathDatabase>(nullptr))
    , m_secretStorage(std::make_unique<SecretStorage>(nullptr))
    , m_config(std::make_unique<LiveSettings>())
    , m_notifier(std::make_unique<Notifier>(*m_config))
    , m_passwordService(std::make_unique<PasswordService>(m_deviceManager.get(), m_database.get(), m_secretStorage.get(), this))
    , m_deviceLifecycleService(std::make_unique<DeviceLifecycleService>(m_deviceManager.get(), m_database.get(), m_secretStorage.get(), this))
    , m_credentialService(std::make_unique<CredentialService>(m_deviceManager.get(), m_database.get(), m_config.get(), m_notifier.get(), this))
    , m_clipboard(std::make_unique<ClipboardManager>())
    , m_keyboard(std::make_unique<PortalKeyboard>(*m_secretStorage))
    , m_modifierKeys(std::make_unique<DesktopModifierKeys>())
    , m_actions(std::make_unique<ActionController>(tools()))
{
    qCDebug(OathDaemonLog) << "OathService: Initializing";

    // Set configuration for device manager (needed for PC/SC rate limiting)
    m_deviceManager->setConfiguration(m_config.get());

    // Initialize database
    if (!m_database->initialize()) {
        qCWarning(OathDaemonLog) << "OathService: Failed to initialize database";
    }
    clearCredentialsCacheIfDisabled();  // The user can also switch it off while the daemon does not run
    m_deviceLifecycleService->forgetOldIds();

    // Connect device lifecycle signals (delegate to DeviceLifecycleService)
    connect(m_deviceManager.get(), &OathDeviceManager::deviceConnected,
            m_deviceLifecycleService.get(), &DeviceLifecycleService::onDeviceConnected);
    connect(m_deviceManager.get(), &OathDeviceManager::deviceDisconnected,
            m_deviceLifecycleService.get(), &DeviceLifecycleService::onDeviceDisconnected);
    connect(m_deviceManager.get(), &OathDeviceManager::passwordStateChanged,
            m_deviceLifecycleService.get(), &DeviceLifecycleService::onPasswordStateChanged);

    // Forward device lifecycle signals from service
    connect(m_deviceLifecycleService.get(), &DeviceLifecycleService::deviceConnected,
            this, &OathService::deviceConnected);
    connect(m_deviceLifecycleService.get(), &DeviceLifecycleService::deviceDisconnected,
            this, &OathService::deviceDisconnected);
    connect(m_deviceManager.get(), &OathDeviceManager::deviceForgotten,
            this, &OathService::deviceForgotten);  // Forward signal directly

    // Forward credential signals from service
    connect(m_credentialService.get(), &CredentialService::credentialsUpdated,
            this, &OathService::credentialsUpdated);
    connect(m_deviceManager.get(), &OathDeviceManager::credentialCacheFetchedForDevice,
            this, &OathService::onCredentialCacheFetched);
    connect(m_config.get(), &OathSettings::enableCredentialsCacheChanged,
            this, &OathService::onCredentialsCacheSwitched);
    connect(m_config.get(), &OathSettings::pcscRateLimitMsChanged,
            this, &OathService::applyRateLimit);
    m_keyboard->setPersistent(m_config->persistPortalSession());
    connect(m_config.get(), &OathSettings::persistPortalSessionChanged, m_keyboard.get(), [this] {
        m_keyboard->setPersistent(m_config->persistPortalSession());
    });
    // So that the first code does not take longer. But not before a key is there, because the user may have to unlock KWallet for it.
    connect(m_deviceManager.get(), &OathDeviceManager::deviceConnected, m_keyboard.get(), [this] {
        if (m_config->persistPortalSession()) {
            m_keyboard->prepare();
        }
    }, Qt::SingleShotConnection);

    // Initialize devices from database after signal connections are established
    // This ensures OathManagerObject receives deviceConnected signals for all known devices
    QTimer::singleShot(0, this, [this] {
        qCDebug(OathDaemonLog) << "OathService: Emitting deviceConnected signals for known devices from database";
        const QList<DeviceInfo> devices = listDevices();
        for (const auto &devInfo : devices) {
            if (!devInfo._internalDeviceId.isEmpty()) {
                qCDebug(OathDaemonLog) << "OathService: Emitting deviceConnected for device:"
                                          << devInfo._internalDeviceId << "isConnected:" << devInfo.isConnected();
                // Emit deviceConnected signal - OathManagerObject will create D-Bus object
                // and call connectToDevice() if device is connected
                Q_EMIT deviceConnected(devInfo._internalDeviceId);
            }
        }
        qCDebug(OathDaemonLog) << "OathService: Device initialization signals emitted for" << devices.size() << "devices";
    });

    qCDebug(OathDaemonLog) << "OathService: Initialization complete";
}

OathService::~OathService()
{
    qCDebug(OathDaemonLog) << "OathService: Destructor";

    // First what the user sees, because a worker can have to wait for its key for long. Nobody uses these any more.
    m_actions.reset();
    m_notifier.reset();
    m_deviceManager->cleanup();  // Workers use the members, so they have to finish before any of those is destroyed
    QCoreApplication::sendPostedEvents(m_database.get());  // What they have left to be stored
}

ActionTools OathService::tools() const
{
    return {
        .devices = m_deviceManager.get(),
        .credentials = m_credentialService.get(),
        .database = m_database.get(),
        .settings = m_config.get(),
        .notifier = m_notifier.get(),
        .clipboard = m_clipboard.get(),
        .keyboard = m_keyboard.get(),
        .modifierKeys = m_modifierKeys.get(),
    };
}

QList<DeviceInfo> OathService::listDevices()
{
    qCDebug(OathDaemonLog) << "OathService: Delegating listDevices to DeviceLifecycleService";
    return m_deviceLifecycleService->listDevices();
}

DeviceInfo OathService::deviceInfo(const QString &deviceId)
{
    return m_deviceLifecycleService->deviceInfo(deviceId);
}

QList<OathCredential> OathService::getCredentials(const QString &deviceId)
{
    qCDebug(OathDaemonLog) << "OathService: Delegating getCredentials to CredentialService";
    return m_credentialService->getCredentials(deviceId);
}

// ICredentialUpdateNotifier interface implementation
QList<OathCredential> OathService::getCredentials()
{
    qCDebug(OathDaemonLog) << "OathService: Delegating getCredentials (all devices) to CredentialService";
    return m_credentialService->getCredentials();
}

OathDevice* OathService::getDevice(const QString &deviceId)
{
    return m_deviceLifecycleService->getDevice(deviceId);
}

CredentialService* OathService::getCredentialService() const
{
    return m_credentialService.get();
}

QDateTime OathService::getDeviceLastSeen(const QString &deviceId) const
{
    return m_deviceLifecycleService->getDeviceLastSeen(deviceId);
}

OathResult<void> OathService::savePassword(const QString &deviceId, const QString &password)
{
    return m_passwordService->savePassword(deviceId, password);
}

OathResult<void> OathService::changePassword(const QString &deviceId,
                                             const QString &oldPassword,
                                             const QString &newPassword)
{
    return m_passwordService->changePassword(deviceId, oldPassword, newPassword);
}

void OathService::forgetDevice(const QString &deviceId)
{
    qCDebug(OathDaemonLog) << "OathService: Delegating forgetDevice to DeviceLifecycleService";
    m_deviceLifecycleService->forgetDevice(deviceId);
}

bool OathService::setDeviceName(const QString &deviceId, const QString &newName)
{
    qCDebug(OathDaemonLog) << "OathService: Delegating setDeviceName to DeviceLifecycleService";
    return m_deviceLifecycleService->setDeviceName(deviceId, newName);
}

AddCredentialResult OathService::addCredential(const QString &deviceId,
                                                  const QString &name,
                                                  const QString &secret,
                                                  const QString &type,
                                                  const QString &algorithm,
                                                  int digits,
                                                  int period,
                                                  int counter,
                                                  bool requireTouch)
{
    qCDebug(OathDaemonLog) << "OathService: Delegating addCredential to CredentialService";
    return m_credentialService->addCredential(deviceId, name, secret, type, algorithm, digits, period, counter, requireTouch);
}

void OathService::onCredentialCacheFetched(const QString &deviceId,
                                             const OathResult<QList<OathCredential>> &credentials)
{
    if (!credentials) {
        qCWarning(OathDaemonLog) << "OathService: Could not read the credentials of" << deviceId << "-" << credentials.error();
        return;
    }
    if (m_config->enableCredentialsCache()) {
        rememberCredentials(deviceId, *credentials);
    }
    Q_EMIT credentialsUpdated(deviceId);
}

void OathService::rememberCredentials(const QString &deviceId, const QList<OathCredential> &credentials)
{
    if (!m_database->saveCredentials(deviceId, credentials)) {
        qCWarning(OathDaemonLog) << "OathService: Failed to save credentials to cache";
    }
}

void OathService::onCredentialsCacheSwitched()
{
    if (m_config->enableCredentialsCache()) {
        const QStringList deviceIds = m_deviceManager->getConnectedDeviceIds();
        for (const QString &deviceId : deviceIds) {
            const OathDevice *const device = m_deviceManager->getDevice(deviceId);
            if (device && device->hasReadCredentials()) {
                rememberCredentials(deviceId, device->credentials());
            }
        }
        return;
    }

    clearCredentialsCacheIfDisabled();
    const QList<OathDatabase::DeviceRecord> records = m_database->getAllDevices();
    for (const OathDatabase::DeviceRecord &record : records) {
        Q_EMIT credentialsUpdated(record.deviceId);  // nobody knows the accounts of a device that is not plugged in any more
    }
}

void OathService::clearCredentialsCacheIfDisabled()
{
    if (!m_config->enableCredentialsCache()) {
        qCDebug(OathDaemonLog) << "OathService: Credentials cache disabled, clearing all cached credentials";
        if (!m_database->clearAllCredentials()) {
            qCWarning(OathDaemonLog) << "OathService: Failed to clear cached credentials";
        } else {
            qCDebug(OathDaemonLog) << "OathService: All cached credentials cleared successfully";
        }
    }
}

void OathService::applyRateLimit()
{
    const int rateLimitMs = m_config->pcscRateLimitMs();
    qCDebug(OathDaemonLog) << "OathService: Updating PC/SC rate limit to" << rateLimitMs << "ms for all devices";
    const QStringList deviceIds = m_deviceManager->getConnectedDeviceIds();
    for (const QString &deviceId : deviceIds) {
        OathDevice *device = m_deviceManager->getDevice(deviceId);
        if (device) {
            device->setRateLimitMs(rateLimitMs);
        }
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
