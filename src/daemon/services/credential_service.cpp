/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "credential_service.h"
#include "../actions/action_readiness.h"
#include "../oath/oath_device_manager.h"
#include "../oath/oath_device.h"
#include "../oath/oath_protocol.h"
#include "../storage/oath_database.h"
#include "../../shared/config/configuration_provider.h"
#include "../logging_categories.h"
#include "../ui/add_credential_dialog.h"
#include "../notification/dbus_notification_manager.h"
#include "utils/device_name_formatter.h"

#include <QTimer>
#include <QThread>
#include <QFutureWatcher>
#include <QMetaObject>
#include <QPointer>
#include <memory>
#include <stop_token>
#include <utility>
#include <QtConcurrent/QtConcurrent>
#include <KLocalizedString>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

/// Leases the device unless it is unplugged or still initializing, when its password is not loaded yet
DeviceLease acquireReadyDevice(OathDeviceManager &manager, const QString &deviceId)
{
    DeviceLease device = manager.acquireDevice(deviceId);
    if (device && shouldDeferActionUntilReady(device->state())) {
        return {};
    }
    return device;
}

} // namespace

CredentialService::CredentialService(OathDeviceManager *deviceManager,
                                   OathDatabase *database,
                                   Shared::ConfigurationProvider *config,
                                   QObject *parent)
    : QObject(parent)
    , m_deviceManager(deviceManager)
    , m_database(database)
    , m_config(config)
    , m_notificationManager(std::make_unique<DBusNotificationManager>(this))
{
    Q_ASSERT(m_deviceManager);
    Q_ASSERT(m_database);
    Q_ASSERT(m_config);

    // Seed code cache when credentials are fetched (includes CALCULATE_ALL codes)
    connect(this, &CredentialService::credentialsUpdated,
            this, &CredentialService::seedCacheFromCredentials);

    // Clear code cache when device disconnects (card handles become invalid)
    connect(m_deviceManager, &OathDeviceManager::deviceDisconnected,
            this, &CredentialService::clearCacheForDevice);

    qCDebug(OathDaemonLog) << "CredentialService: Initialized with code cache";
}

CredentialService::~CredentialService() = default;

// === Code Cache Helpers ===

QString CredentialService::cacheKey(const QString &deviceId, const QString &credentialName)
{
    return deviceId + QStringLiteral("/") + credentialName;
}

void CredentialService::seedCacheFromCredentials(const QString &deviceId)
{
    auto *device = m_deviceManager->getDevice(deviceId);
    if (!device) {
        return;
    }

    const auto credentials = device->credentials();
    int seeded = 0;

    for (const auto &cred : credentials) {
        // Only cache TOTP codes that don't require touch and have a valid code
        if (!cred.isTotp || cred.requiresTouch || cred.code.isEmpty() || cred.validUntil <= 0) {
            continue;
        }

        const qint64 currentTime = QDateTime::currentSecsSinceEpoch();
        if (cred.validUntil <= currentTime) {
            continue; // Already expired
        }

        const QString key = cacheKey(deviceId, cred.originalName);
        m_codeCache[key] = {.code = cred.code, .validUntil = cred.validUntil, .period = cred.period};
        seeded++;
    }

    if (seeded > 0) {
        qCDebug(OathDaemonLog) << "CredentialService: Seeded code cache with" << seeded
                                  << "codes from CALCULATE_ALL for device:" << deviceId;
    }
}

void CredentialService::clearCacheForDevice(const QString &deviceId)
{
    const QString prefix = deviceId + QStringLiteral("/");
    int removed = 0;

    auto it = m_codeCache.begin();
    while (it != m_codeCache.end()) {
        if (it.key().startsWith(prefix)) {
            it = m_codeCache.erase(it);
            removed++;
        } else {
            ++it;
        }
    }

    // Also clear pending generations for this device
    auto pit = m_pendingGenerations.begin();
    while (pit != m_pendingGenerations.end()) {
        if (pit->startsWith(prefix)) {
            pit = m_pendingGenerations.erase(pit);
        } else {
            ++pit;
        }
    }

    if (removed > 0) {
        qCDebug(OathDaemonLog) << "CredentialService: Cleared" << removed
                                  << "cached codes for device:" << deviceId;
    }
}

void CredentialService::appendCachedCredentialsForOfflineDevice(
    const QString &deviceId,
    QList<OathCredential> &credentialsList)
{
    if (!m_config->enableCredentialsCache()) {
        return;
    }

    // Skip if device is currently connected AND credentials already in list
    // (but allow if credentials list is empty - device connected but not initialized yet)
    if (m_deviceManager->getDevice(deviceId) && !credentialsList.isEmpty()) {
        return;
    }

    // Get cached credentials for this offline device (or connected but not initialized)
    auto cached = m_database->getCredentials(deviceId);
    if (!cached.isEmpty()) {
        qCDebug(OathDaemonLog) << "CredentialService: Adding" << cached.size()
                                  << "cached credentials for offline device:" << deviceId;
        credentialsList.append(cached);
    }
}

QList<OathCredential> CredentialService::getCredentials(const QString &deviceId)
{
    qCDebug(OathDaemonLog) << "CredentialService: getCredentials for device:" << deviceId;

    QList<OathCredential> credentials;

    if (deviceId.isEmpty()) {
        // Get from all connected devices
        credentials = m_deviceManager->getCredentials();

        // Add cached credentials for all offline devices
        auto allDevices = m_database->getAllDevices();
        for (const auto &deviceRecord : allDevices) {
            appendCachedCredentialsForOfflineDevice(deviceRecord.deviceId, credentials);
        }
    } else {
        // Get from specific device
        auto *device = m_deviceManager->getDevice(deviceId);
        if (device) {
            credentials = device->credentials();
            // If device is connected but credentials not yet loaded in memory, fall back to cache
            if (credentials.isEmpty()) {
                qCDebug(OathDaemonLog) << "CredentialService: Device connected but credentials not in memory, using database cache";
                appendCachedCredentialsForOfflineDevice(deviceId, credentials);
            }
        } else {
            // Device offline - try cached credentials
            appendCachedCredentialsForOfflineDevice(deviceId, credentials);
        }
    }

    qCDebug(OathDaemonLog) << "CredentialService: Returning" << credentials.size() << "credentials";
    return credentials;
}

QList<OathCredential> CredentialService::getCredentials()
{
    // Delegate to existing method with empty deviceId (= all devices)
    return getCredentials(QString());
}

GenerateCodeResult CredentialService::generateCode(const QString &deviceId,
                                                   const QString &credentialName)
{
    qCDebug(OathDaemonLog) << "CredentialService: generateCode for credential:"
                              << credentialName << "on device:" << deviceId;

    // Get device instance
    const DeviceLease device = m_deviceManager->acquireDevice(deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "CredentialService: Device" << deviceId << "not found";
        return {.code = QString(), .validUntil = 0};
    }

    // Generate code directly on device
    auto result = device->generateCode(credentialName);

    if (result.isError()) {
        qCWarning(OathDaemonLog) << "CredentialService: Failed to generate code:" << result.error();
        return {.code = QString(), .validUntil = 0};
    }

    const QString code = result.value();

    // Get credential to find its period
    int period = 30; // Default period
    auto credentials = device->credentials();
    for (const auto &cred : credentials) {
        if (cred.originalName == credentialName) {
            period = cred.period;
            qCDebug(OathDaemonLog) << "CredentialService: Found credential period:" << period;
            break;
        }
    }

    // Calculate validUntil using actual period
    qint64 const currentTime = QDateTime::currentSecsSinceEpoch();
    qint64 const timeInPeriod = currentTime % period;
    qint64 const validityRemaining = period - timeInPeriod;
    const qint64 validUntil = currentTime + validityRemaining;

    qCDebug(OathDaemonLog) << "CredentialService: Generated code, period:" << period
                              << "valid until:" << validUntil;
    return {.code = code, .validUntil = validUntil};
}

bool CredentialService::needsInteractiveMode(const QString &deviceId,
                                             const QString &name,
                                             const QString &secret)
{
    return deviceId.isEmpty() || name.isEmpty() || secret.isEmpty();
}

AddCredentialResult CredentialService::addCredential(const QString &deviceId,
                                                    const QString &name,
                                                    const QString &secret,
                                                    const QString &type,
                                                    const QString &algorithm,
                                                    int digits,
                                                    int period,
                                                    int counter,
                                                    bool requireTouch)
{
    qCDebug(OathDaemonLog) << "CredentialService: addCredential called - device:" << deviceId
                              << "name:" << name << "hasSecret:" << !secret.isEmpty();

    // Check if we need interactive mode (dialog)
    if (needsInteractiveMode(deviceId, name, secret)) {
        qCDebug(OathDaemonLog) << "CredentialService: Using interactive mode (showing dialog asynchronously)";

        // Prepare initial data with provided parameters (or defaults)
        OathCredentialData initialData;
        if (name.contains(QStringLiteral(":"))) {
            QStringList parts = name.split(QStringLiteral(":"));
            if (parts.size() >= 2) {
                initialData.issuer = parts[0];
                initialData.account = parts.mid(1).join(QStringLiteral(":"));
            }
        } else {
            initialData.issuer = name;
        }
        initialData.name = name;
        initialData.secret = secret;
        initialData.type = type.toUpper() == QStringLiteral("HOTP") ? OathType::HOTP : OathType::TOTP;
        initialData.algorithm = algorithmFromString(algorithm.isEmpty() ? QStringLiteral("SHA1") : algorithm);
        initialData.digits = digits > 0 ? digits : 6;
        initialData.period = period > 0 ? period : 30;
        initialData.counter = counter > 0 ? static_cast<quint32>(counter) : 0;
        initialData.requireTouch = requireTouch;

        // Show dialog directly (avoids race condition with D-Bus call return)
        // Dialog will handle device availability and wait for connection if needed
        showAddCredentialDialogAsync(deviceId, initialData);

        return {QStringLiteral("Interactive"), i18n("Showing credential dialog")};
    }

    // Automatic mode - all required parameters provided
    qCDebug(OathDaemonLog) << "CredentialService: Using automatic mode (no dialog)";

    // Get device instance
    const DeviceLease device = m_deviceManager->acquireDevice(deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "CredentialService: Device" << deviceId << "not found";
        return {QStringLiteral("Error"), i18n("Device not found")};
    }

    // Build credential data from parameters (with defaults for empty values)
    OathCredentialData data;
    data.name = name;
    data.secret = secret;

    // Parse type (default: TOTP)
    const QString typeUpper = type.toUpper();
    if (typeUpper == QStringLiteral("HOTP")) {
        data.type = OathType::HOTP;
    } else if (typeUpper == QStringLiteral("TOTP") || type.isEmpty()) {
        data.type = OathType::TOTP; // Default to TOTP
    } else {
        qCWarning(OathDaemonLog) << "CredentialService: Invalid type:" << type;
        return {QStringLiteral("Error"), i18n("Invalid credential type (must be TOTP or HOTP)")};
    }

    // Parse algorithm (default: SHA1)
    data.algorithm = algorithmFromString(algorithm.isEmpty() ? QStringLiteral("SHA1") : algorithm);

    // Apply defaults for numeric parameters
    data.digits = digits > 0 ? digits : 6;           // Default: 6 digits
    data.period = period > 0 ? period : 30;          // Default: 30 seconds
    data.counter = counter > 0 ? static_cast<quint32>(counter) : 0;
    data.requireTouch = requireTouch;

    // Encode period in credential name for TOTP (ykman-compatible format: [period/]issuer:account)
    // Only prepend period if it's non-standard (not 30 seconds)
    if (data.type == OathType::TOTP && data.period != 30) {
        data.name = QString::number(data.period) + QStringLiteral("/") + data.name;
        qCDebug(OathDaemonLog) << "CredentialService: Encoded period in name:" << data.name;
    }

    // Split name into issuer and account if not already set
    if (data.name.contains(QStringLiteral(":"))) {
        QStringList parts = data.name.split(QStringLiteral(":"));
        if (parts.size() >= 2) {
            data.issuer = parts[0];
            data.account = parts.mid(1).join(QStringLiteral(":"));
        }
    } else {
        data.issuer = data.name;
        data.account = QString();
    }

    // Validate data
    const QString validationError = data.validate();
    if (!validationError.isEmpty()) {
        qCWarning(OathDaemonLog) << "CredentialService: Validation failed:" << validationError;
        return {QStringLiteral("Error"), validationError};
    }

    // Add credential to device
    auto result = device->addCredential(data);

    if (result.isError()) {
        qCWarning(OathDaemonLog) << "CredentialService: Failed to add credential:" << result.error();
        return {QStringLiteral("Error"), result.error()};
    }

    qCDebug(OathDaemonLog) << "CredentialService: Credential added successfully";
    return {QStringLiteral("Success"), QString::fromUtf8(OathProtocol::storedName(data.name))};
}

bool CredentialService::deleteCredential(const QString &deviceId, const QString &credentialName)
{
    qCDebug(OathDaemonLog) << "CredentialService: deleteCredential" << credentialName << "device:" << deviceId;

    if (credentialName.isEmpty()) {
        qCWarning(OathDaemonLog) << "CredentialService: Empty credential name";
        return false;
    }

    // Get device instance
    const DeviceLease device = m_deviceManager->acquireDevice(deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "CredentialService: Device" << deviceId << "not found";
        return false;
    }

    // Call deleteCredential on device
    const Result<void> result = device->deleteCredential(credentialName);

    if (result.isSuccess()) {
        qCDebug(OathDaemonLog) << "CredentialService: Credential deleted successfully";

        // Emit signal to notify clients that credentials changed
        Q_EMIT credentialsUpdated(deviceId);

        return true;
    } else {
        qCWarning(OathDaemonLog) << "CredentialService: Failed to delete credential:" << result.error();
        return false;
    }
}

// === ASYNC API IMPLEMENTATIONS ===

void CredentialService::generateCodeAsync(const QString &deviceId, const QString &credentialName)
{
    qCDebug(OathDaemonLog) << "CredentialService: generateCodeAsync for credential:"
                              << credentialName << "on device:" << deviceId;

    // Validate input
    if (deviceId.isEmpty() || credentialName.isEmpty()) {
        qCWarning(OathDaemonLog) << "CredentialService: Invalid parameters (empty deviceId or credentialName)";
        Q_EMIT codeGenerated(deviceId, credentialName, QString(), 0,
                           i18n("Invalid parameters: deviceId and credentialName cannot be empty"));
        return;
    }

    const QString key = cacheKey(deviceId, credentialName);

    // Check code cache first - return cached code if still valid with enough remaining time
    if (const auto it = m_codeCache.constFind(key); it != m_codeCache.constEnd()) {
        const qint64 currentTime = QDateTime::currentSecsSinceEpoch();
        const qint64 remaining = it->validUntil - currentTime;
        const qint64 minRemaining = it->period / 2;

        if (remaining > minRemaining) {
            qCDebug(OathDaemonLog) << "CredentialService: Cache hit for" << credentialName
                                      << "- remaining:" << remaining << "s (min:" << minRemaining << "s)";
            // Emit via queued invocation to maintain async contract
            QMetaObject::invokeMethod(this, [this, deviceId, credentialName, code = it->code, validUntil = it->validUntil]() {
                Q_EMIT codeGenerated(deviceId, credentialName, code, validUntil, QString());
            }, Qt::QueuedConnection);
            return;
        }

        // Cache expired or near-expiry - remove and regenerate
        qCDebug(OathDaemonLog) << "CredentialService: Cache near-expiry for" << credentialName
                                  << "- remaining:" << remaining << "s, regenerating";
        m_codeCache.erase(it);
    }

    // Check if generation already in progress for this credential
    if (m_pendingGenerations.contains(key)) {
        qCDebug(OathDaemonLog) << "CredentialService: Generation already pending for" << credentialName
                                  << "- skipping duplicate";
        return;
    }

    // Acquire an RAII lease so the device cannot be freed while the worker uses it
    // (hot-unplug / Forget during generateCode would otherwise be a UAF) — TASK-021.
    auto lease = std::make_shared<DeviceLease>(m_deviceManager->acquireDevice(deviceId));
    if (!*lease) {
        qCWarning(OathDaemonLog) << "CredentialService: Device" << deviceId << "not found";
        Q_EMIT codeGenerated(deviceId, credentialName, QString(), 0, i18n("Device not found"));
        return;
    }
    OathDevice *device = lease->get();

    // Mark generation as pending
    m_pendingGenerations.insert(key);

    // Run PC/SC operation in background thread. The lease (captured by value) keeps
    // the device alive for the whole worker; it is released when the worker ends.
    [[maybe_unused]] auto future = QtConcurrent::run([this, lease, device, deviceId, credentialName, key]() {
        qCDebug(OathDaemonLog) << "CredentialService: [Worker] Generating code for:" << credentialName;

        // PC/SC operation (100-500ms, or longer if touch required)
        auto result = device->generateCode(credentialName);

        // Get credential to find its period
        int period = 30; // Default period
        auto credentials = device->credentials();
        for (const auto &cred : credentials) {
            if (cred.originalName == credentialName) {
                period = cred.period;
                break;
            }
        }

        // Calculate validUntil
        qint64 validUntil = 0;
        QString code;
        QString error;

        if (result.isSuccess()) {
            code = result.value();
            qint64 const currentTime = QDateTime::currentSecsSinceEpoch();
            qint64 const timeInPeriod = currentTime % period;
            qint64 const validityRemaining = period - timeInPeriod;
            validUntil = currentTime + validityRemaining;
            qCDebug(OathDaemonLog) << "CredentialService: [Worker] Code generated, valid until:" << validUntil;
        } else {
            error = result.error();
            qCWarning(OathDaemonLog) << "CredentialService: [Worker] Failed to generate code:" << error;
        }

        // Emit result on main thread and update cache
        QMetaObject::invokeMethod(this, [this, deviceId, credentialName, code, validUntil, error, key, period]() {
            // Remove from pending set
            m_pendingGenerations.remove(key);

            // Cache successful TOTP results
            if (error.isEmpty() && !code.isEmpty() && validUntil > 0) {
                m_codeCache[key] = {.code = code, .validUntil = validUntil, .period = period};
            }

            Q_EMIT codeGenerated(deviceId, credentialName, code, validUntil, error);
        }, Qt::QueuedConnection);
    });
}

void CredentialService::deleteCredentialAsync(const QString &deviceId, const QString &credentialName)
{
    qCDebug(OathDaemonLog) << "CredentialService: deleteCredentialAsync" << credentialName << "device:" << deviceId;

    // Validate input
    if (credentialName.isEmpty()) {
        qCWarning(OathDaemonLog) << "CredentialService: Empty credential name";
        Q_EMIT credentialDeleted(deviceId, credentialName, false, i18n("Credential name cannot be empty"));
        return;
    }

    // Acquire an RAII lease so the device cannot be freed while the worker uses it
    // (hot-unplug / Forget during delete would otherwise be a UAF) — TASK-021.
    auto lease = std::make_shared<DeviceLease>(m_deviceManager->acquireDevice(deviceId));
    if (!*lease) {
        qCWarning(OathDaemonLog) << "CredentialService: Device" << deviceId << "not found";
        Q_EMIT credentialDeleted(deviceId, credentialName, false, i18n("Device not found"));
        return;
    }
    OathDevice *device = lease->get();

    // Run PC/SC operation in background thread. The lease (captured by value) keeps
    // the device alive for the whole worker; it is released when the worker ends.
    [[maybe_unused]] auto future = QtConcurrent::run([this, lease, device, deviceId, credentialName]() {
        qCDebug(OathDaemonLog) << "CredentialService: [Worker] Deleting credential:" << credentialName;

        // PC/SC operation (100-500ms)
        const Result<void> result = device->deleteCredential(credentialName);

        bool success = false;
        QString error;

        if (result.isSuccess()) {
            success = true;
            qCDebug(OathDaemonLog) << "CredentialService: [Worker] Credential deleted successfully";
        } else {
            error = result.error();
            qCWarning(OathDaemonLog) << "CredentialService: [Worker] Failed to delete credential:" << error;
        }

        // Emit result on main thread
        QMetaObject::invokeMethod(this, [this, deviceId, credentialName, success, error]() {
            Q_EMIT credentialDeleted(deviceId, credentialName, success, error);

            // Also emit credentialsUpdated if successful
            if (success) {
                Q_EMIT credentialsUpdated(deviceId);
            }
        }, Qt::QueuedConnection);
    });
}

void CredentialService::showAddCredentialDialogAsync(const QString &deviceId,
                                                     const OathCredentialData &initialData)
{
    Q_ASSERT(QThread::currentThread() == thread());  // widgets only work on the GUI thread

    qCDebug(OathDaemonLog) << "CredentialService: Showing add credential dialog asynchronously";

    // Get all available devices (connected and disconnected)
    const QList<DeviceInfo> availableDevices = getAvailableDevices();

    // Create dialog on heap (deleted by showSaveResult on success, or below when the user closes it)
    auto *dialog = new AddCredentialDialog(initialData, availableDevices, deviceId);

    // Keep dialog alive in active dialogs list (important for disconnected device waiting)
    m_activeDialogs.append(dialog);

    // Remove from list when dialog is destroyed
    connect(dialog, &QObject::destroyed, this, [this, dialog]() {
        m_activeDialogs.removeAll(dialog);
        qCDebug(OathDaemonLog) << "CredentialService: Dialog destroyed, removed from active list";
    });

    // Closing must cancel: a dialog that is only hidden goes on waiting and writes to the device later.
    // The worker thread must not touch the dialog, so it gets a flag to look at.
    std::stop_source closed;
    const std::stop_token cancelled = closed.get_token();
    connect(dialog, &QDialog::rejected, dialog, [dialog, closed = std::move(closed)] mutable {
        closed.request_stop();
        dialog->deleteLater();
    });

    // Connect credentialReadyToSave signal to handle async save
    connect(dialog, &AddCredentialDialog::credentialReadyToSave,
            this, [this, dialog, cancelled](const OathCredentialData &data, const QString &selectedDeviceId) {
        qCDebug(OathDaemonLog) << "CredentialService: Credential ready to save -"
                                  << "name:" << data.name
                                  << "issuer:" << data.issuer
                                  << "account:" << data.account
                                  << "type:" << (data.type == OathType::TOTP ? "TOTP" : "HOTP")
                                  << "algorithm:" << static_cast<int>(data.algorithm)
                                  << "digits:" << data.digits
                                  << "period:" << data.period
                                  << "requireTouch:" << data.requireTouch
                                  << "secret length:" << data.secret.length()
                                  << "device:" << selectedDeviceId;

        if (selectedDeviceId.isEmpty()) {
            qCWarning(OathDaemonLog) << "CredentialService: No device selected";
            dialog->showSaveResult(false, i18n("No device selected"));
            return;
        }

        DeviceLease readyDevice = acquireReadyDevice(*m_deviceManager, selectedDeviceId);
        if (!readyDevice) {
            qCDebug(OathDaemonLog) << "CredentialService: Device not ready, waiting for it:" << selectedDeviceId;

            // Update dialog overlay
            dialog->updateOverlayStatus(i18n("Waiting for device connection"));

            // Wait until the credentials are fetched: after deviceConnected alone, the password
            // may not be loaded yet. Tie the connection's lifetime to the
            // dialog (context = dialog) so it auto-disconnects if the dialog is
            // destroyed, and guard the captured pointer with QPointer — no leaked
            // QMetaObject::Connection and no use-after-free on the cancel /
            // device-never-connected path (TASK-030).
            const QPointer<AddCredentialDialog> guard(dialog);
            auto connection = std::make_shared<QMetaObject::Connection>();
            *connection = connect(m_deviceManager, &OathDeviceManager::credentialCacheFetchedForDevice,
                    dialog, [this, guard, data, selectedDeviceId, cancelled, connection](const QString &deviceId) {
                if (deviceId != selectedDeviceId || !guard) {
                    return;
                }
                DeviceLease readyDevice = acquireReadyDevice(*m_deviceManager, deviceId);
                if (!readyDevice) {
                    return;  // unplugged in the meantime, so go on waiting
                }
                qCDebug(OathDaemonLog) << "CredentialService: Device ready:" << deviceId;

                // Single-shot: disconnect after the first matching device.
                QObject::disconnect(*connection);

                guard->updateOverlayStatus(i18n("Device connected - saving credential"));

                // Save credential asynchronously (extracted helper method)
                saveCredentialToDeviceAsync(std::move(readyDevice), data, guard, cancelled);
            });

            return;  // Exit early - wait for device
        }

        // Save credential asynchronously (extracted helper method)
        saveCredentialToDeviceAsync(std::move(readyDevice), data, dialog, cancelled);
    });

    // Ensure dialog is visible and on top (important for daemon processes without main window)
    dialog->setWindowFlags(Qt::Dialog | Qt::WindowStaysOnTopHint);
    dialog->show();
    dialog->activateWindow();
    dialog->raise();
}

QList<DeviceInfo> CredentialService::getAvailableDevices()
{
    // Get all devices from database (includes firmware/model info)
    const QList<OathDatabase::DeviceRecord> allDeviceRecords = m_database->getAllDevices();

    // Get currently connected device IDs
    const QList<QString> connectedIds = m_deviceManager->getConnectedDeviceIds();

    QList<DeviceInfo> availableDevices;

    // Build DeviceInfo for each device (connected or not)
    for (const auto &record : allDeviceRecords) {
        DeviceInfo deviceInfo;
        deviceInfo._internalDeviceId = record.deviceId;
        // Set state based on connection status (simplified - actual state comes from device manager)
        deviceInfo.state = connectedIds.contains(record.deviceId) ? Shared::DeviceState::Ready : Shared::DeviceState::Disconnected;
        deviceInfo.deviceName = DeviceNameFormatter::getDeviceDisplayName(record.deviceId, m_database);
        deviceInfo.firmwareVersion = record.firmwareVersion;
        deviceInfo.deviceModel = modelToString(record.deviceModel);
        deviceInfo.serialNumber = record.serialNumber;
        deviceInfo.formFactor = formFactorToString(record.formFactor);

        availableDevices.append(deviceInfo);

        qCDebug(OathDaemonLog) << "CredentialService: Available device -"
                                  << "id:" << deviceInfo._internalDeviceId
                                  << "name:" << deviceInfo.deviceName
                                  << "connected:" << deviceInfo.isConnected()
                                  << "firmware:" << deviceInfo.firmwareVersion.toString()
                                  << "model:" << deviceInfo.deviceModel;
    }

    qCDebug(OathDaemonLog) << "CredentialService: Total available devices:" << availableDevices.size();
    return availableDevices;
}

void CredentialService::saveCredentialToDeviceAsync(DeviceLease device,
                                                     const OathCredentialData &data,
                                                     const QPointer<AddCredentialDialog> &dialog,
                                                     const std::stop_token &cancelled)
{
    // Share the RAII lease so the device cannot be freed while the add-credential
    // worker runs (hot-unplug / Forget mid-save would otherwise be a UAF) — TASK-021.
    const auto lease = std::make_shared<DeviceLease>(std::move(device));
    OathDevice *dev = lease->get();

    // Run addCredential in background thread to avoid blocking UI. The lease (captured
    // by value) keeps the device alive for the worker and the result watcher.
    QFuture<Result<void>> const future = QtConcurrent::run([lease, dev, data, cancelled]() -> Result<void> {
        qCDebug(OathDaemonLog) << "CredentialService: Background thread - starting addCredential";

        // Make copy for modification
        OathCredentialData dialogData = data;

        // Encode period in credential name for TOTP (ykman-compatible format)
        if (dialogData.type == OathType::TOTP && dialogData.period != 30) {
            dialogData.name = QString::number(dialogData.period) + QStringLiteral("/") + dialogData.name;
            qCDebug(OathDaemonLog) << "CredentialService: Encoded period in name:" << dialogData.name;
        }

        // PC/SC operation in background thread
        return dev->addCredential(dialogData, OathDevice::IfExists::Refuse, cancelled);
    });

    // Watch future and handle result in UI thread
    auto *watcher = new QFutureWatcher<Result<void>>(this);
    connect(watcher, &QFutureWatcher<Result<void>>::finished,
            this, [this, watcher, dialog, lease, dev, data]() {
        qCDebug(OathDaemonLog) << "CredentialService: Background thread finished";

        auto result = watcher->result();

        if (result.isSuccess()) {
            qCDebug(OathDaemonLog) << "CredentialService: Credential added successfully";

            // Trigger credential refresh
            dev->updateCredentialCacheAsync();

            // Show success notification if enabled
            if (m_config->showNotifications()) {
                m_notificationManager->showNotification(
                    i18n("YubiKey OATH"),
                    0,
                    QStringLiteral("yubikey"),
                    i18n("Credential Added"),
                    i18n("Credential '%1' has been added successfully", data.name),
                    QStringList(),
                    QVariantMap(),
                    5000
                );
            }

            // Show success in dialog
            if (dialog) {
                dialog->showSaveResult(true, i18n("Credential added successfully"));
            }

            // Emit signal
            Q_EMIT credentialsUpdated(dev->deviceId());
        } else {
            qCWarning(OathDaemonLog) << "CredentialService: Failed to add credential:" << result.error();
            if (dialog) {
                dialog->showSaveResult(false, result.error());
            }
        }

        watcher->deleteLater();
    });

    watcher->setFuture(future);
}

} // namespace Daemon
} // namespace YubiKeyOath
