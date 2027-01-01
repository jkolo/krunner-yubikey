/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "action_tools.h"

#include "oath/oath_device.h"
#include "oath/oath_device_manager.h"
#include "storage/oath_database.h"
#include "utils/device_name_formatter.h"

#include <optional>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

/// @param record What the database knows of the key, if anything
DeviceInfo describe(const ActionTools &tools, const QString &keyId, const std::optional<OathDatabase::DeviceRecord> &record)
{
    DeviceInfo key;
    key._internalDeviceId = keyId;
    if (const OathDevice *const device = tools.devices->getDevice(keyId)) {
        key.state = device->state();
        key.hasValidPassword = device->hasValidPassword();
        key.firmwareVersion = device->firmwareVersion();
        key.model = device->deviceModel();
        key.serialNumber = device->serialNumber();
    }
    if (record) {
        // Better than what the device tells: an answer can have got lost this time
        key.firmwareVersion = record->firmwareVersion;
        key.model = DeviceModel(record->deviceModel);
        key.serialNumber = record->serialNumber;
        key.deviceName = record->deviceName;
    }
    if (key.deviceName.isEmpty()) {
        key.deviceName = DeviceNameFormatter::generateDefaultName(keyId, key.model, key.serialNumber, tools.database);
    }
    return key;
}

} // namespace

QList<DeviceInfo> ActionTools::keys() const
{
    QList<DeviceInfo> keys;
    QStringList withoutRecord = devices->getConnectedDeviceIds();
    const QList<OathDatabase::DeviceRecord> records = database->getAllDevices();
    for (const OathDatabase::DeviceRecord &record : records) {
        keys << describe(*this, record.deviceId, record);
        withoutRecord.removeOne(record.deviceId);
    }
    // Every key gets a record, unless the database does not work
    for (const QString &keyId : std::as_const(withoutRecord)) {
        keys << describe(*this, keyId, std::nullopt);
    }
    return keys;
}

DeviceInfo ActionTools::key(const QString &keyId) const
{
    return describe(*this, keyId, database->getDevice(keyId));
}

} // namespace Daemon
} // namespace YubiKeyOath
