/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "credential_service.h"
#include "code_calculation.h"
#include "../actions/notifier.h"
#include "../oath/oath_device_manager.h"
#include "../oath/oath_device.h"
#include "../oath/oath_protocol.h"
#include "../storage/oath_database.h"
#include "oath_settings.h"
#include "../logging_categories.h"
#include "../ui/add_credential_dialog.h"
#include "../ui/error_text.h"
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

/// Leases the device as soon as its password is known, if it has one. Until then it would seem to be locked.
OathResult<DeviceLease> acquireDevice(OathDeviceManager &manager, const QString &deviceId)
{
    DeviceLease device = manager.acquireDevice(deviceId);
    if (!device) {
        return std::unexpected(OathError{.kind = OathError::Kind::CardGone});
    }
    if (device->state() < DeviceState::FetchingCredentials) {
        return std::unexpected(OathError{.kind = OathError::Kind::NotReady});
    }
    return device;
}

/// Leases the device unless it is unplugged or still initializing, when its password is not loaded yet
DeviceLease acquireReadyDevice(OathDeviceManager &manager, const QString &deviceId)
{
    DeviceLease device = manager.acquireDevice(deviceId);
    if (device && device->state() < DeviceState::Ready) {
        return {};
    }
    return device;
}

} // namespace

CredentialService::CredentialService(OathDeviceManager *deviceManager,
                                   OathDatabase *database,
                                   const Shared::OathSettings *config,
                                   Notifier *notifier,
                                   QObject *parent)
    : QObject(parent)
    , m_deviceManager(deviceManager)
    , m_database(database)
    , m_config(config)
    , m_notifier(notifier)
{
    Q_ASSERT(m_deviceManager);
    Q_ASSERT(m_database);
    Q_ASSERT(m_config);
    Q_ASSERT(m_notifier);

    connect(m_deviceManager, &OathDeviceManager::deviceDisconnected, this, &CredentialService::forgetCalculations);
    connect(m_deviceManager, &OathDeviceManager::deviceForgotten, this, &CredentialService::forgetCalculations);
    connect(m_deviceManager, &OathDeviceManager::credentialCacheFetchedForDevice, this, &CredentialService::forgetCodes);
    connect(this, &CredentialService::credentialsUpdated, this, &CredentialService::forgetCodes);

    qCDebug(OathDaemonLog) << "CredentialService: Initialized with code cache";
}

CredentialService::~CredentialService()
{
    qDeleteAll(std::exchange(m_activeDialogs, {}));  // Nobody could save what they contain
}

void CredentialService::forgetCodes(const QString &deviceId)
{
    m_codes.removeIf([&deviceId](const auto &entry) { return entry.key().first == deviceId; });
    for (const auto &[id, calculation] : std::as_const(m_calculations).asKeyValueRange()) {
        if (id.first == deviceId) {
            calculation->m_isCurrent = false;
        }
    }
}

void CredentialService::forgetCalculations(const QString &deviceId)
{
    forgetCodes(deviceId);
    m_calculations.removeIf([&deviceId](const auto &entry) { return entry.key().first == deviceId; });
}

void CredentialService::onTouchRequired(const QString &deviceId)
{
    for (const auto &[id, calculation] : std::as_const(m_calculations).asKeyValueRange()) {
        if (id.first == deviceId && !calculation->isWaitingForTouch()) {
            calculation->waitForTouch();
        }
    }
}

QList<OathCredential> CredentialService::getCredentials(const QString &deviceId)
{
    const OathDevice *const device = m_deviceManager->getDevice(deviceId);
    if (device && device->hasReadCredentials()) {
        return device->credentials();
    }
    return m_config->enableCredentialsCache() ? m_database->getCredentials(deviceId) : QList<OathCredential>();
}

QList<OathCredential> CredentialService::getCredentials()
{
    QStringList deviceIds = m_deviceManager->getConnectedDeviceIds();
    const QList<OathDatabase::DeviceRecord> knownDevices = m_database->getAllDevices();
    for (const OathDatabase::DeviceRecord &device : knownDevices) {
        if (!deviceIds.contains(device.deviceId)) {
            deviceIds.append(device.deviceId);
        }
    }

    QList<OathCredential> credentials;
    for (const QString &deviceId : std::as_const(deviceIds)) {
        credentials.append(getCredentials(deviceId));
    }
    return credentials;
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

        return {.status = QStringLiteral("Interactive"), .message = i18n("Showing credential dialog")};
    }

    // Automatic mode - all required parameters provided
    qCDebug(OathDaemonLog) << "CredentialService: Using automatic mode (no dialog)";

    // Get device instance
    const OathResult<DeviceLease> device = acquireDevice(*m_deviceManager, deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "CredentialService: Cannot use device" << deviceId << "-" << device.error();
        return {.status = QStringLiteral("Error"), .message = errorText(device.error())};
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
        return {.status = QStringLiteral("Error"), .message = i18n("Invalid credential type (must be TOTP or HOTP)")};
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
        return {.status = QStringLiteral("Error"), .message = validationError};
    }

    // Add credential to device
    const OathResult<void> added = (*device)->addCredential(data);
    if (!added) {
        qCWarning(OathDaemonLog) << "CredentialService: Failed to add credential:" << added.error();
        return {.status = QStringLiteral("Error"), .message = errorText(added.error())};
    }

    qCDebug(OathDaemonLog) << "CredentialService: Credential added successfully";
    QMetaObject::invokeMethod(this, [this, deviceId] { Q_EMIT credentialsUpdated(deviceId); }, Qt::QueuedConnection);
    return {.status = QStringLiteral("Success"), .message = QString::fromUtf8(OathProtocol::storedName(data.name))};
}

std::shared_ptr<CodeCalculation> CredentialService::calculateCode(const QString &deviceId, const QString &credentialName)
{
    const CodeId id(deviceId, credentialName);
    if (const std::shared_ptr<CodeCalculation> running = m_calculations.value(id);
        running && running->m_stage != CodeCalculation::Stage::GivenUp) {
        ++running->m_interested;
        return running;
    }

    auto calculation = std::make_shared<CodeCalculation>();
    calculation->m_interested = 1;
    const auto finishLater = [this, calculation](const OathResult<GenerateCodeResult> &code) {
        QMetaObject::invokeMethod(this, [calculation, code] { calculation->finish(code); }, Qt::QueuedConnection);
    };
    constexpr qint64 MIN_REMAINING = 15;  // seconds in which the user can still use the code
    if (const auto last = m_codes.constFind(id);
        last != m_codes.cend() && last->validUntil - QDateTime::currentSecsSinceEpoch() > MIN_REMAINING) {
        finishLater(*last);
        return calculation;
    }
    OathResult<DeviceLease> device = acquireDevice(*m_deviceManager, deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "CredentialService: Cannot use device" << deviceId << "-" << device.error();
        finishLater(std::unexpected(device.error()));
        return calculation;
    }

    m_calculations.insert(id, calculation);
    connect(calculation.get(), &CodeCalculation::touchRequired, this, [this, deviceId] { onTouchRequired(deviceId); });
    const auto isBlinking = [&deviceId](const auto &entry) { return entry.first.first == deviceId && entry.second->isWaitingForTouch(); };
    if (std::ranges::any_of(std::as_const(m_calculations).asKeyValueRange(), isBlinking)) {
        calculation->waitForTouch();
    }
    [[maybe_unused]] const auto future = QtConcurrent::run([this, device = *std::move(device), calculation, id] mutable {
        const auto onCalculation = [&calculation](const OathCredential &credential) {
            if (!calculation->tryEnter(CodeCalculation::Stage::Begun)) {
                return false;
            }
            QMetaObject::invokeMethod(calculation.get(), [calculation = calculation.get(), credential] { calculation->begin(credential); },
                                      Qt::QueuedConnection);
            return true;
        };
        const OathResult<GenerateCodeResult> code = device->generateCode(id.second, onCalculation);
        if (!code && code.error().kind != OathError::Kind::Cancelled) {
            qCWarning(OathDaemonLog) << "CredentialService: No code from device" << id.first << "-" << code.error();
        }
        // It has a timer, so it must not be destroyed in this thread
        QMetaObject::invokeMethod(this, [this, id, code, calculation = std::move(calculation)] {
            if (m_calculations.value(id) == calculation) {
                m_calculations.remove(id);
            }
            if (calculation->m_isCurrent && code && code->validUntil > 0) {  // A HOTP code can be used only once
                m_codes.insert(id, *code);
            }
            calculation->finish(code);
        }, Qt::QueuedConnection);
    });
    return calculation;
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
    OathResult<DeviceLease> acquired = acquireDevice(*m_deviceManager, deviceId);
    if (!acquired) {
        qCWarning(OathDaemonLog) << "CredentialService: Cannot use device" << deviceId << "-" << acquired.error();
        Q_EMIT credentialDeleted(deviceId, credentialName, false, errorText(acquired.error()));
        return;
    }
    const auto lease = std::make_shared<DeviceLease>(*std::move(acquired));
    OathDevice *device = lease->get();

    // Run PC/SC operation in background thread. The lease (captured by value) keeps
    // the device alive for the whole worker; it is released when the worker ends.
    [[maybe_unused]] const auto future = QtConcurrent::run([this, lease, device, deviceId, credentialName] {
        qCDebug(OathDaemonLog) << "CredentialService: [Worker] Deleting credential:" << credentialName;

        // PC/SC operation (100-500ms)
        const OathResult<void> deleted = device->deleteCredential(credentialName);
        if (!deleted) {
            qCWarning(OathDaemonLog) << "CredentialService: [Worker] Failed to delete credential:" << deleted.error();
        }

        // Emit result on main thread
        QMetaObject::invokeMethod(this, [this, deviceId, credentialName, deleted] {
            Q_EMIT credentialDeleted(deviceId, credentialName, deleted.has_value(), deleted ? QString() : errorText(deleted.error()));

            // Also emit credentialsUpdated if successful
            if (deleted) {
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
    connect(dialog, &QObject::destroyed, this, [this, dialog] {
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
            const auto connection = std::make_shared<QMetaObject::Connection>();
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
        deviceInfo.model = DeviceModel(record.deviceModel);
        deviceInfo.serialNumber = record.serialNumber;
        deviceInfo.formFactor = formFactorToString(record.formFactor);

        availableDevices.append(deviceInfo);

        qCDebug(OathDaemonLog) << "CredentialService: Available device -"
                                  << "id:" << deviceInfo._internalDeviceId
                                  << "name:" << deviceInfo.deviceName
                                  << "connected:" << deviceInfo.isConnected()
                                  << "firmware:" << deviceInfo.firmwareVersion.toString()
                                  << "model:" << deviceInfo.model.name();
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
    QFuture<OathResult<void>> const future = QtConcurrent::run([lease, dev, data, cancelled] -> OathResult<void> {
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
    auto *watcher = new QFutureWatcher<OathResult<void>>(this);
    connect(watcher, &QFutureWatcher<OathResult<void>>::finished,
            this, [this, watcher, dialog, lease, dev, data] {
        qCDebug(OathDaemonLog) << "CredentialService: Background thread finished";

        const OathResult<void> added = watcher->result();
        if (added) {
            qCDebug(OathDaemonLog) << "CredentialService: Credential added successfully";

            m_notifier->showInfo(i18n("Credential Added"), i18n("Credential '%1' has been added successfully", data.name));

            // Show success in dialog
            if (dialog) {
                dialog->showSaveResult(true, i18n("Credential added successfully"));
            }

            // Emit signal
            Q_EMIT credentialsUpdated(dev->deviceId());
        } else {
            qCWarning(OathDaemonLog) << "CredentialService: Failed to add credential:" << added.error();
            if (dialog) {
                dialog->showSaveResult(false, errorText(added.error()));
            }
        }

        watcher->deleteLater();
    });

    watcher->setFuture(future);
}

} // namespace Daemon
} // namespace YubiKeyOath
