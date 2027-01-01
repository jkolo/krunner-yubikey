/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "device_registry.h"

#include "logging_categories.h"
#include "oath/oath_device.h"
#include "oath/oath_device_manager.h"
#include "password_service.h"
#include "storage/secret_storage.h"

#include <QRegularExpression>

#include <algorithm>
#include <ranges>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

constexpr qsizetype MAX_NAME_LENGTH = 64;

/// Compares what a key has told earlier with what it tells now. This can be less, because the owner has disabled an
/// application of the key, or because an answer got lost.
bool knowsMore(const OathDatabase::DeviceRecord &record, const OathDevice &device)
{
    if ((record.serialNumber != 0) != (device.serialNumber() != 0)) {
        return record.serialNumber != 0;
    }
    return !device.hasCompleteDetails() && record.deviceModel != 0;
}

/// @return The name of a key that does not tell its model
QString nameFromId(const QString &deviceId)
{
    return QStringLiteral("YubiKey (...%1)").arg(deviceId.right(8));
}

/// @return Whether the daemon has chosen the name, and not the user
bool hasDefaultName(const OathDatabase::DeviceRecord &record)
{
    // Version 2.6.0 and older guessed which Nitrokey 3 it was, and did not recognize every YubiKey
    static const QString OLD_MODELS = QStringLiteral("Nitrokey 3[AC]?(?: Mini)?(?: NFC)?|Unknown YubiKey");
    const QString models = QRegularExpression::escape(DeviceModel(record.deviceModel).name()) + QLatin1Char('|') + OLD_MODELS;
    const QString end = record.serialNumber != 0 ? QStringLiteral(" - %1").arg(record.serialNumber) : QStringLiteral("(?: \\d+)?");
    const QRegularExpression pattern(QRegularExpression::anchoredPattern(QStringLiteral("(?:%1)%2").arg(models, end)));
    const QString firstDefault = QStringLiteral("YubiKey ") + record.deviceId;  // of version 1.0
    return record.deviceName == nameFromId(record.deviceId) || record.deviceName == firstDefault
        || pattern.match(record.deviceName).hasMatch();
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

DeviceRegistry::DeviceRegistry(OathDeviceManager &manager, OathDatabase &database, PasswordService &passwords)
    : m_manager(manager)
    , m_database(database)
    , m_passwords(passwords)
{
    connect(&m_manager, &OathDeviceManager::deviceConnected, this, &DeviceRegistry::onDeviceConnected);
    connect(&m_manager, &OathDeviceManager::deviceDisconnected, this, &DeviceRegistry::onDeviceDisconnected);
    connect(&m_manager, &OathDeviceManager::passwordStateChanged, this, &DeviceRegistry::onPasswordStateChanged);
    forgetOldIds();
}

QList<DeviceInfo> DeviceRegistry::devices() const
{
    QList<DeviceInfo> devices;
    QStringList withoutRecord = m_manager.getConnectedDeviceIds();  // which only happens if the database does not work
    const QList<Record> records = m_database.devices();
    for (const Record &record : records) {
        devices << describe(record.deviceId, record);
        withoutRecord.removeOne(record.deviceId);
    }
    for (const QString &deviceId : std::as_const(withoutRecord)) {
        devices << describe(deviceId, std::nullopt);
    }
    return devices;
}

DeviceInfo DeviceRegistry::device(const QString &deviceId) const
{
    return describe(deviceId, m_database.device(deviceId));
}

DeviceInfo DeviceRegistry::describe(const QString &deviceId, const std::optional<Record> &record) const
{
    DeviceInfo info;
    info.deviceId = deviceId;
    if (record) {
        info.deviceName = record->deviceName;
        info.firmwareVersion = record->firmwareVersion;
        info.serialNumber = record->serialNumber;
        info.model = DeviceModel(record->deviceModel);
        info.formFactor = formFactorToString(record->formFactor);
        info.requiresPassword = record->requiresPassword;
        info.lastSeen = record->lastSeen;
    }
    if (const OathDevice *const device = m_manager.getDevice(deviceId)) {
        if (!record || !knowsMore(*record, *device)) {
            info.firmwareVersion = device->firmwareVersion();
            info.serialNumber = device->serialNumber();
            info.model = device->deviceModel();
            info.formFactor = formFactorToString(device->formFactor());
        }
        info.state = device->state();
        info.requiresPassword = device->requiresPassword();
        info.hasValidPassword = device->hasValidPassword();
    } else {
        info.hasValidPassword = true;  // Nobody has to enter it yet. KWallet will only be asked when the key is there.
    }
    if (info.deviceName.isEmpty()) {
        info.deviceName = defaultName(deviceId, info.model, info.serialNumber);
    }
    return info;
}

QString DeviceRegistry::defaultName(const QString &deviceId, const DeviceModel &model, quint32 serialNumber) const
{
    const QString modelName = model.name();
    if (modelName.isEmpty()) {
        return nameFromId(deviceId);
    }
    if (serialNumber > 0) {
        return QStringLiteral("%1 - %2").arg(modelName).arg(serialNumber);
    }

    const QList<Record> records = m_database.devices();
    const auto isTaken = [&records, &deviceId](const QString &name) {
        return std::ranges::any_of(records, [&](const Record &record) { return record.deviceId != deviceId && record.deviceName == name; });
    };
    QString name = modelName;
    for (int number = 2; isTaken(name); ++number) {
        name = QStringLiteral("%1 %2").arg(modelName).arg(number);
    }
    return name;
}

bool DeviceRegistry::rename(const QString &deviceId, const QString &name)
{
    std::optional<Record> record = m_database.device(deviceId);
    const QString newName = name.trimmed();
    if (!record || newName.isEmpty() || newName.length() > MAX_NAME_LENGTH) {
        return false;
    }
    record->deviceName = newName;
    return m_database.save(*record);
}

void DeviceRegistry::forget(const QString &deviceId)
{
    const QString id = deviceId;  // NOLINT(performance-unnecessary-copy-initialization) The D-Bus object that it is from gets deleted
    qCInfo(OathDaemonLog) << "Forgetting device" << id;
    // Without a password there is at most an old one in the wallet, for which the user does not have to open it
    const auto caller = device(id).requiresPassword ? SecretStorage::Caller::User : SecretStorage::Caller::Daemon;
    m_manager.forgetDevice(id);
    m_database.removeDevice(id);
    m_passwords.forgetPassword(id, caller);
    Q_EMIT deviceForgotten(id);
    m_manager.connectAgain(id);
}

void DeviceRegistry::onDeviceConnected(const QString &deviceId)
{
    OathDevice *const device = m_manager.getDevice(deviceId);
    if (!device) {
        return;
    }
    device->setState(DeviceState::Connecting);
    updateRecord(*device);
    forgetOldIds(deviceId);
    if (device->requiresPassword()) {
        device->setState(DeviceState::Authenticating);
        m_passwords.unlock(*device);
    } else {
        m_manager.readCredentials(*device);
    }
    Q_EMIT deviceConnected(deviceId);
}

void DeviceRegistry::onDeviceDisconnected(const QString &deviceId)
{
    if (std::optional<Record> record = m_database.device(deviceId)) {
        record->lastSeen = QDateTime::currentDateTime();
        m_database.save(*record);
    }
    Q_EMIT deviceDisconnected(deviceId);
}

void DeviceRegistry::onPasswordStateChanged(const QString &deviceId)
{
    if (const OathDevice *const device = m_manager.getDevice(deviceId)) {
        m_database.setRequiresPassword(deviceId, device->requiresPassword());
    }
}

void DeviceRegistry::updateRecord(const OathDevice &device)
{
    const QString deviceId = device.deviceId();
    const DeviceModel model = device.deviceModel();
    const quint32 serialNumber = device.serialNumber();
    const std::optional<Record> old = m_database.device(deviceId);
    Record record = old.value_or(Record());
    if (!old) {
        record.deviceId = deviceId;
        record.deviceName = defaultName(deviceId, model, serialNumber);
    }
    record.requiresPassword = device.requiresPassword();
    record.lastSeen = QDateTime::currentDateTime();
    if (!old || !knowsMore(*old, device)) {
        record.firmwareVersion = device.firmwareVersion();
        record.deviceModel = model.code();
        record.serialNumber = serialNumber;
        record.formFactor = device.formFactor();

        // Only a name that the user has not changed, and only if there is more to tell now
        const bool isBetterKnown = model.brand() != DeviceBrand::Unknown
            && old && (old->deviceModel != model.code() || (old->serialNumber == 0 && serialNumber != 0));
        if (isBetterKnown && hasDefaultName(*old)) {
            record.deviceName = defaultName(deviceId, model, serialNumber);
        }
    }
    m_database.save(record);
}

void DeviceRegistry::forgetOldIds()
{
    const QList<Record> records = m_database.devices();
    for (const Record &record : records | std::views::reverse) {
        forgetOldIds(record.deviceId);  // which does nothing for a record that is already gone
    }
}

void DeviceRegistry::forgetOldIds(const QString &deviceId)
{
    std::optional<Record> current = m_database.device(deviceId);
    if (!current) {
        return;
    }
    const QList<Record> records = m_database.devices();
    for (const Record &old : records | std::views::reverse) {
        if (old.deviceId == deviceId || !isSameKey(old, *current)) {
            continue;
        }
        qCInfo(OathDaemonLog) << "Device" << old.deviceId << "was reset. Its ID is now" << deviceId;
        m_manager.forgetOldId(old.deviceId, deviceId);
        m_database.removeDevice(old.deviceId);
        if (old.requiresPassword) {
            m_passwords.forgetPassword(old.deviceId, SecretStorage::Caller::Daemon);
        }
        Q_EMIT deviceForgotten(old.deviceId);
        if (hasDefaultName(*current) && !hasDefaultName(old)) {
            current->deviceName = old.deviceName;
            m_database.save(*current);
        }
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
