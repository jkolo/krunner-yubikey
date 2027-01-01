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

QList<DeviceInfo> ActionTools::keys() const
{
    QStringList keyIds;
    const QList<OathDatabase::DeviceRecord> records = database->getAllDevices();
    for (const OathDatabase::DeviceRecord &record : records) {
        keyIds << record.deviceId;
    }
    // Every key gets a record, unless the database does not work
    keyIds << devices->getConnectedDeviceIds();
    keyIds.removeDuplicates();

    QList<DeviceInfo> keys;
    for (const QString &keyId : std::as_const(keyIds)) {
        keys << key(keyId);
    }
    return keys;
}

DeviceInfo ActionTools::key(const QString &keyId) const
{
    DeviceInfo key;
    key._internalDeviceId = keyId;
    if (const OathDevice *const device = devices->getDevice(keyId)) {
        key.state = device->state();
        key.hasValidPassword = device->hasValidPassword();
        key.firmwareVersion = device->firmwareVersion();
        key.model = device->deviceModel();
        key.serialNumber = device->serialNumber();
    }
    if (const std::optional<OathDatabase::DeviceRecord> record = database->getDevice(keyId)) {
        // Better than what the device tells: an answer can have got lost this time
        key.firmwareVersion = record->firmwareVersion;
        key.model = DeviceModel(record->deviceModel);
        key.serialNumber = record->serialNumber;
        key.deviceName = record->deviceName;
    }
    if (key.deviceName.isEmpty()) {
        key.deviceName = DeviceNameFormatter::generateDefaultName(keyId, key.model, key.serialNumber, database);
    }
    return key;
}

} // namespace Daemon
} // namespace YubiKeyOath
