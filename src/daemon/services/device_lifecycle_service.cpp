/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "device_lifecycle_service.h"
#include "../oath/oath_device_manager.h"
#include "../oath/oath_device.h"
#include "../storage/oath_database.h"
#include "../storage/secret_storage.h"
#include "../logging_categories.h"
#include "utils/device_name_formatter.h"
#include "shared/types/device_model.h"

#include <QSet>
#include <QMetaObject>
#include <QtConcurrent>

#include <ranges>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

/// Compares what a key has told earlier with what it tells now. This can be less, because the owner has disabled an
/// application of the key, or because an answer got lost.
bool knowsMore(const OathDatabase::DeviceRecord &record, const OathDevice &device)
{
    if ((record.serialNumber != 0) != (device.serialNumber() != 0)) {
        return record.serialNumber != 0;
    }
    return !device.hasCompleteDetails() && record.deviceModel != 0;
}

bool hasDefaultName(const OathDatabase::DeviceRecord &record)
{
    return DeviceNameFormatter::isDefaultName(record.deviceName, record.deviceId, record.deviceModel, record.serialNumber);
}

/// @return Whether the records are of the same key. Only within a brand does each key have a serial number of its own.
bool isSameKey(const OathDatabase::DeviceRecord &record, const OathDatabase::DeviceRecord &other)
{
    const DeviceBrand brand = DeviceModel(record.deviceModel).brand();
    const DeviceBrand otherBrand = DeviceModel(other.deviceModel).brand();
    return record.serialNumber != 0 && record.serialNumber == other.serialNumber
        && (brand == otherBrand || brand == DeviceBrand::Unknown || otherBrand == DeviceBrand::Unknown);
}

} // namespace

DeviceLifecycleService::DeviceLifecycleService(OathDeviceManager *deviceManager,
                                             OathDatabase *database,
                                             SecretStorage *secretStorage,
                                             QObject *parent)
    : QObject(parent)
    , m_deviceManager(deviceManager)
    , m_database(database)
    , m_secretStorage(secretStorage)
{
    Q_ASSERT(m_deviceManager);
    Q_ASSERT(m_database);
    Q_ASSERT(m_secretStorage);

    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Initialized";
}

QList<DeviceInfo> DeviceLifecycleService::listDevices()
{
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: listDevices called";

    QList<DeviceInfo> devices;

    // Get connected devices
    const QStringList connectedDeviceIds = m_deviceManager->getConnectedDeviceIds();

    // Get known devices from database
    const QList<OathDatabase::DeviceRecord> knownDevices = m_database->getAllDevices();

    // Merge device lists
    QSet<QString> allDeviceIds;
    for (const QString &deviceId : connectedDeviceIds) {
        allDeviceIds.insert(deviceId);
    }
    for (const auto &record : knownDevices) {
        allDeviceIds.insert(record.deviceId);
    }

    for (const QString &deviceId : std::as_const(allDeviceIds)) {
        devices.append(deviceInfo(deviceId));
    }

    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Returning" << devices.size() << "devices";
    return devices;
}

DeviceInfo DeviceLifecycleService::deviceInfo(const QString &deviceId)
{
    DeviceInfo info;
    info._internalDeviceId = deviceId;

    const OathDevice *const device = m_deviceManager->getDevice(deviceId);
    info.state = device ? device->state() : Shared::DeviceState::Disconnected;
    if (device) {
        info.firmwareVersion = device->firmwareVersion();
        info.model = device->deviceModel();
        info.serialNumber = device->serialNumber();
        info.formFactor = formFactorToString(device->formFactor());
        info.requiresPassword = device->requiresPassword();
        info.hasValidPassword = device->hasValidPassword();
    }

    if (const std::optional<OathDatabase::DeviceRecord> record = m_database->getDevice(deviceId)) {
        info.deviceName = DeviceNameFormatter::getDeviceDisplayName(deviceId, m_database);
        info.lastSeen = record->lastSeen;
        if (!device) {
            info.requiresPassword = record->requiresPassword;
        }
        if (!device || knowsMore(*record, *device)) {
            info.serialNumber = record->serialNumber;
            info.firmwareVersion = record->firmwareVersion;
            info.model = DeviceModel(record->deviceModel);
            info.formFactor = formFactorToString(record->formFactor);
        }
    } else {
        info.deviceName = generateDefaultDeviceName(deviceId);
        m_database->addDevice(deviceId, info.deviceName, info.requiresPassword);
    }

    if (device) {
        m_database->updateLastSeen(deviceId);
    } else {
        info.hasValidPassword = true;  // Nobody has to enter it yet. KWallet will only be asked when the device is there.
    }
    return info;
}

OathDevice* DeviceLifecycleService::getDevice(const QString &deviceId)
{
    return m_deviceManager->getDevice(deviceId);
}

QList<QString> DeviceLifecycleService::getConnectedDeviceIds() const
{
    return m_deviceManager->getConnectedDeviceIds();
}

QDateTime DeviceLifecycleService::getDeviceLastSeen(const QString &deviceId) const
{
    auto deviceRecord = m_database->getDevice(deviceId);
    if (deviceRecord.has_value()) {
        return deviceRecord->lastSeen;
    }
    return {}; // Invalid QDateTime if device not in database
}

bool DeviceLifecycleService::setDeviceName(const QString &deviceId, const QString &newName)
{
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: setDeviceName for device:" << deviceId
                              << "new name:" << newName;

    // Validate input
    const QString trimmedName = newName.trimmed();
    if (deviceId.isEmpty() || trimmedName.isEmpty()) {
        qCWarning(OathDaemonLog) << "DeviceLifecycleService: Invalid device ID or name (empty after trim)";
        return false;
    }

    // Validate name length (max 64 chars)
    if (trimmedName.length() > 64) {
        qCWarning(OathDaemonLog) << "DeviceLifecycleService: Name too long (max 64 chars)";
        return false;
    }

    // Check if device exists in database
    if (!m_database->hasDevice(deviceId)) {
        qCWarning(OathDaemonLog) << "DeviceLifecycleService: Device not found in database:" << deviceId;
        return false;
    }

    // Update device name in database
    const bool success = m_database->updateDeviceName(deviceId, trimmedName);

    if (success) {
        qCDebug(OathDaemonLog) << "DeviceLifecycleService: Device name updated successfully";
    } else {
        qCWarning(OathDaemonLog) << "DeviceLifecycleService: Failed to update device name in database";
    }

    return success;
}

void DeviceLifecycleService::forgetDevice(const QString &deviceId)
{
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: forgetDevice:" << deviceId;

    // IMPORTANT: Order matters to prevent race condition!
    // 1. Remove password from KWallet FIRST (before device is re-detected)
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Removing password from KWallet";
    m_secretStorage->removePassword(deviceId);

    // 2. Remove from database
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Removing device from database";
    if (!m_database->removeDevice(deviceId)) {
        qCWarning(OathDaemonLog) << "DeviceLifecycleService: Failed to remove device from database:" << deviceId;
        qCWarning(OathDaemonLog) << "DeviceLifecycleService: Continuing with memory cleanup despite database failure";
    }

    // 3. Record forget timestamp for debounce (prevents immediate re-detection)
    m_lastForgetTimestamp[deviceId] = QDateTime::currentMSecsSinceEpoch();
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Recorded forget timestamp for debounce";

    // 4. Clear device from memory LAST
    // This may trigger immediate re-detection if device is physically connected,
    // but password and database entry are already gone, and debounce will prevent re-add
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Clearing device from memory";
    clearDeviceFromMemory(deviceId);

    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Device forgotten (password, database, memory cleared)";
}

void DeviceLifecycleService::onDeviceConnected(const QString &deviceId)
{
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Device connected:" << deviceId;

    // Debounce: ignore re-detection shortly after forget (prevents dev_XXXXXXXX paths)
    // 500ms grace period allows PC/SC state to settle properly
    if (m_lastForgetTimestamp.contains(deviceId)) {
        const qint64 timeSinceForget = QDateTime::currentMSecsSinceEpoch() - m_lastForgetTimestamp[deviceId];
        if (timeSinceForget < 500) {
            qCDebug(OathDaemonLog) << "DeviceLifecycleService: Ignoring re-detection"
                                       << timeSinceForget << "ms after forget (debounce)";
            return;
        }
        // Grace period expired, clear timestamp
        m_lastForgetTimestamp.remove(deviceId);
        qCDebug(OathDaemonLog) << "DeviceLifecycleService: Debounce expired, processing connection";
    }

    // Get device pointer to access requiresPassword
    auto *device = m_deviceManager->getDevice(deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "DeviceLifecycleService: Device not found in manager:" << deviceId;
        return;
    }

    // Set initial state: Connecting
    device->setState(Shared::DeviceState::Connecting);

    if (!m_database->hasDevice(deviceId)) {
        m_database->addDevice(deviceId, generateDefaultDeviceName(deviceId), device->requiresPassword());
    }
    onPasswordStateChanged(deviceId);  // by another program, while the key was not here
    updateRecord(*device);
    forgetOldIds(deviceId);

    if (device->requiresPassword()) {
        qCDebug(OathDaemonLog) << "DeviceLifecycleService: Device requires password, loading ASYNCHRONOUSLY from KWallet:" << deviceId;

        // Set device state to Authenticating (password loading phase)
        device->setState(Shared::DeviceState::Authenticating);

        // Load password asynchronously to avoid blocking daemon startup. Hold an RAII
        // lease so the device can't be freed while the (slow) KWallet load worker and
        // its main-thread result handler run — a hot-unplug/Forget meanwhile would
        // otherwise leave a dangling device pointer (TASK-021).
        const auto lease = std::make_shared<DeviceLease>(m_deviceManager->acquireDevice(deviceId));
        if (!*lease) {
            qCWarning(OathDaemonLog) << "DeviceLifecycleService: Device gone before async password load:" << deviceId;
            return;
        }
        OathDevice *dev = lease->get();
        [[maybe_unused]] const auto future = QtConcurrent::run([this, deviceId, lease, dev] {
            qCDebug(OathDaemonLog) << "[Worker] Loading password from KWallet for device:" << deviceId;

            const QString password = m_secretStorage->loadPasswordSync(deviceId).data();

            // Process result on main thread (lease keeps the device alive until then)
            QMetaObject::invokeMethod(this, [deviceId, lease, dev, password] {
                if (password.isEmpty()) {
                    qCDebug(OathDaemonLog) << "DeviceLifecycleService: No password in KWallet for device:" << deviceId;
                } else {
                    dev->suggestPassword(password);
                }
                dev->updateCredentialCacheAsync();
            }, Qt::QueuedConnection);
        });
    } else {
        device->updateCredentialCacheAsync();
    }

    Q_EMIT deviceConnected(deviceId);
}

void DeviceLifecycleService::onPasswordStateChanged(const QString &deviceId)
{
    if (const OathDevice *device = m_deviceManager->getDevice(deviceId)) {
        m_database->setRequiresPassword(deviceId, device->requiresPassword());
    }
}

void DeviceLifecycleService::forgetOldIds()
{
    const QList<OathDatabase::DeviceRecord> records = m_database->getAllDevices();
    for (const OathDatabase::DeviceRecord &record : records | std::views::reverse) {
        forgetOldIds(record.deviceId);  // which does nothing for a record that is already gone
    }
}

void DeviceLifecycleService::forgetOldIds(const QString &deviceId)
{
    const std::optional<OathDatabase::DeviceRecord> current = m_database->getDevice(deviceId);
    if (!current) {
        return;
    }
    bool needsName = hasDefaultName(*current);
    const QList<OathDatabase::DeviceRecord> records = m_database->getAllDevices();
    for (const OathDatabase::DeviceRecord &old : records | std::views::reverse) {
        if (old.deviceId == deviceId || !isSameKey(old, *current)) {
            continue;
        }
        qCInfo(OathDaemonLog) << "Device" << old.deviceId << "was reset. Its ID is now" << deviceId;
        if (old.requiresPassword) {
            // In the background, because KWallet can ask the user to unlock the wallet. If they refuse, an unused password stays there.
            [[maybe_unused]] const auto future = QtConcurrent::run([storage = m_secretStorage, oldId = old.deviceId] {
                storage->removePassword(oldId);
            });
        }
        m_database->removeDevice(old.deviceId);
        clearDeviceFromMemory(old.deviceId);
        if (needsName && !hasDefaultName(old)) {
            m_database->updateDeviceName(deviceId, old.deviceName);
            needsName = false;
        }
    }
}

void DeviceLifecycleService::updateRecord(const OathDevice &device)
{
    const QString deviceId = device.deviceId();
    const DeviceModel model = device.deviceModel();
    const quint32 serialNumber = device.serialNumber();
    const std::optional<OathDatabase::DeviceRecord> old = m_database->getDevice(deviceId);
    if (old && knowsMore(*old, device)) {
        return;
    }
    if (!old || !m_database->updateDeviceInfo(deviceId, device.firmwareVersion(), model.code(), serialNumber, device.formFactor())) {
        qCWarning(OathDaemonLog) << "DeviceLifecycleService: Failed to update device info in database for:" << deviceId;
        return;
    }

    // Only a name that the user has not changed, and only if there is more to tell now
    const bool isBetterKnown = model.brand() != DeviceBrand::Unknown
        && (old->deviceModel != model.code() || (old->serialNumber == 0 && serialNumber != 0));
    if (isBetterKnown && hasDefaultName(*old)) {
        m_database->updateDeviceName(deviceId, generateDefaultDeviceName(deviceId, model, serialNumber, m_database));
    }
}

void DeviceLifecycleService::onDeviceDisconnected(const QString &deviceId)
{
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Device disconnected:" << deviceId;

    // Update last seen timestamp in database
    m_database->updateLastSeen(deviceId);

    Q_EMIT deviceDisconnected(deviceId);
}

void DeviceLifecycleService::clearDeviceFromMemory(const QString &deviceId)
{
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Clearing device from memory:" << deviceId;

    // removeDeviceFromMemory() will delete the device object
    // Destructor handles PC/SC cleanup automatically
    m_deviceManager->removeDeviceFromMemory(deviceId);
    qCDebug(OathDaemonLog) << "DeviceLifecycleService: Device cleared from memory";
}

QString DeviceLifecycleService::generateDefaultDeviceName(const QString &deviceId) const
{
    return DeviceNameFormatter::generateDefaultName(deviceId);
}

QString DeviceLifecycleService::generateDefaultDeviceName(const QString &deviceId,
                                                          const Shared::DeviceModel& deviceModel,
                                                          quint32 serialNumber,
                                                          OathDatabase *database) const
{
    return DeviceNameFormatter::generateDefaultName(deviceId, deviceModel, serialNumber, database);
}

} // namespace Daemon
} // namespace YubiKeyOath
