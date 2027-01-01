/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "password_service.h"
#include "../oath/oath_device_manager.h"
#include "../oath/oath_device.h"
#include "../storage/oath_database.h"
#include "../storage/secret_storage.h"
#include "../logging_categories.h"

namespace YubiKeyOath {
namespace Daemon {

PasswordService::PasswordService(OathDeviceManager *deviceManager,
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

    qCDebug(OathDaemonLog) << "PasswordService: Initialized";
}

OathResult<void> PasswordService::savePassword(const QString &deviceId, const QString &password)
{
    const DeviceLease device = m_deviceManager->acquireDevice(deviceId);
    if (!device) {
        return std::unexpected(OathError{.kind = OathError::Kind::CardGone});
    }
    return device->authenticateWithPassword(password).and_then([&] {
        return storePassword(*device.get(), password);
    });
}

OathResult<void> PasswordService::changePassword(const QString &deviceId,
                                                 const QString &oldPassword,
                                                 const QString &newPassword)
{
    const DeviceLease device = m_deviceManager->acquireDevice(deviceId);
    if (!device) {
        return std::unexpected(OathError{.kind = OathError::Kind::CardGone});
    }
    return device->changePassword(oldPassword, newPassword).and_then([&] {
        qCInfo(OathDaemonLog) << "PasswordService: Password changed on device" << deviceId;
        return storePassword(*device.get(), newPassword);
    });
}

OathResult<void> PasswordService::storePassword(OathDevice &device, const QString &password)
{
    const QString deviceId = device.deviceId();
    const bool requiresPassword = device.requiresPassword();
    device.updateCredentialCacheAsync();  // first, because the wallet may have to ask the user
    const bool isStored = requiresPassword ? m_secretStorage->savePassword(password, deviceId)
                                           : m_secretStorage->removePassword(deviceId);
    setRequiresPassword(deviceId, requiresPassword);

    if (requiresPassword && !isStored) {
        return std::unexpected(OathError{.kind = OathError::Kind::PasswordNotSaved});
    }
    return {};
}

void PasswordService::setRequiresPassword(const QString &deviceId, bool requiresPassword)
{
    QMetaObject::invokeMethod(m_database, [database = m_database, secretStorage = m_secretStorage, deviceId, requiresPassword] {
        // If the database does not work, it does not have the device either
        const bool isDatabaseWorking = database->setRequiresPassword(deviceId, requiresPassword);
        if (requiresPassword && isDatabaseWorking && !database->hasDevice(deviceId)) {
            qCDebug(OathDaemonLog) << "PasswordService: Device was forgotten in the meantime:" << deviceId;
            secretStorage->removePassword(deviceId);
        }
    });
}

} // namespace Daemon
} // namespace YubiKeyOath
