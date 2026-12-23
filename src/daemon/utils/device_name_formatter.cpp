/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "device_name_formatter.h"
#include "daemon/storage/oath_database.h"

#include <QRegularExpression>

#include <algorithm>

namespace YubiKeyOath {
namespace Daemon {

using namespace YubiKeyOath::Shared;

namespace DeviceNameFormatter {

QString generateDefaultName(const QString &deviceId,
                            const DeviceModel &deviceModel,
                            quint32 serialNumber,
                            OathDatabase *database)
{
    const QString modelName = deviceModel.name();
    if (modelName.isEmpty()) {
        return generateDefaultName(deviceId);
    }
    if (serialNumber > 0) {
        return QStringLiteral("%1 - %2").arg(modelName).arg(serialNumber);
    }

    // Without a serial number, keys of the same model need another one to tell them apart
    const QList<OathDatabase::DeviceRecord> devices = database->getAllDevices();
    const auto isTaken = [&devices, &deviceId](const QString &name) {
        return std::ranges::any_of(devices, [&](const OathDatabase::DeviceRecord &device) {
            return device.deviceId != deviceId && device.deviceName == name;
        });
    };
    QString name = modelName;
    for (int number = 2; isTaken(name); ++number) {
        name = QStringLiteral("%1 %2").arg(modelName).arg(number);
    }
    return name;
}

bool isDefaultName(const QString &name, const QString &deviceId, quint32 modelCode, quint32 serialNumber)
{
    // Version 2.6.0 and older guessed which Nitrokey 3 it was, and did not recognize every YubiKey
    static const QString OLD_MODELS = QStringLiteral("Nitrokey 3[AC]?(?: Mini)?(?: NFC)?|Unknown YubiKey");
    const QString models = QRegularExpression::escape(DeviceModel(modelCode).name()) + QLatin1Char('|') + OLD_MODELS;
    const QString end = serialNumber != 0 ? QStringLiteral(" - %1").arg(serialNumber) : QStringLiteral("(?: \\d+)?");
    const QRegularExpression pattern(QRegularExpression::anchoredPattern(QStringLiteral("(?:%1)%2").arg(models, end)));
    const QString firstDefault = QStringLiteral("YubiKey ") + deviceId;  // of version 1.0
    return name == generateDefaultName(deviceId) || name == firstDefault || pattern.match(name).hasMatch();
}

QString getDeviceDisplayName(const QString &deviceId,
                             OathDatabase *database)
{
    // Try to get custom name from database
    auto deviceRecord = database->getDevice(deviceId);
    if (deviceRecord.has_value() && !deviceRecord->deviceName.isEmpty()) {
        return deviceRecord->deviceName;
    }

    // Fall back to generated default name
    return generateDefaultName(deviceId);
}

} // namespace DeviceNameFormatter

} // namespace Daemon
} // namespace YubiKeyOath
