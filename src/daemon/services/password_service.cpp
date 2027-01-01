/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "password_service.h"
#include "../infrastructure/pcsc_worker_pool.h"
#include "../logging_categories.h"
#include "../oath/oath_device.h"
#include "../oath/oath_device_manager.h"
#include "../storage/oath_database.h"

#include <QPointer>
#include <QPromise>

#include <memory>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

PasswordService::PasswordService(OathDeviceManager &deviceManager, OathDatabase &database, SecretStorage &secretStorage,
                                 QObject *parent)
    : QObject(parent)
    , m_deviceManager(deviceManager)
    , m_database(database)
    , m_secretStorage(secretStorage)
{
}

void PasswordService::unlock(OathDevice &device)
{
    m_secretStorage.loadPassword(device.deviceId(), SecretStorage::Caller::Daemon)
        .then(this, [this, device = QPointer(&device)](const SecureMemory::SecureString &password) {
            if (!device || m_deviceManager.getDevice(device->deviceId()) != device) {
                return;  // It was unplugged meanwhile
            }
            if (!password.isEmpty()) {
                device->suggestPassword(password.data());
            }
            m_deviceManager.readCredentials(*device);
        });
}

QFuture<OathResult<void>> PasswordService::savePassword(const QString &deviceId, const QString &password)
{
    return run(deviceId, password, [password](OathDevice &device) { return device.authenticateWithPassword(password); });
}

QFuture<OathResult<void>> PasswordService::changePassword(const QString &deviceId, const QString &oldPassword,
                                                          const QString &newPassword)
{
    return run(deviceId, newPassword, [oldPassword, newPassword](OathDevice &device) {
        return device.changePassword(oldPassword, newPassword);
    });
}

void PasswordService::forgetPassword(const QString &deviceId, SecretStorage::Caller caller)
{
    ++m_timesForgotten[deviceId];
    m_secretStorage.removePassword(deviceId, caller);
}

QFuture<OathResult<void>> PasswordService::run(const QString &deviceId, const QString &password,
                                               std::function<OathResult<void>(OathDevice &)> operation)
{
    DeviceLease device = m_deviceManager.acquireDevice(deviceId);
    if (!device) {
        return QtFuture::makeReadyValueFuture(OathResult<void>(std::unexpected(OathError{.kind = OathError::Kind::CardGone})));
    }
    const auto promise = std::make_shared<QPromise<OathResult<void>>>();
    promise->start();
    const auto finish = [promise](const OathResult<void> &result) {
        promise->addResult(result);
        promise->finish();
    };
    const auto store = [this, deviceId, password, finish, timesForgotten = m_timesForgotten.value(deviceId)](bool isNeeded) {
        m_database.setRequiresPassword(deviceId, isNeeded);
        if (!isNeeded) {
            m_secretStorage.removePassword(deviceId, SecretStorage::Caller::User);
            finish({});
        } else if (m_timesForgotten.value(deviceId) != timesForgotten) {
            qCDebug(OathDaemonLog) << "Device was forgotten in the meantime:" << deviceId;
            finish({});
        } else {
            // Without "this", so that the caller also gets an answer if the daemon has to stop now
            m_secretStorage.savePassword(deviceId, password, SecretStorage::Caller::User).then([finish](bool isStored) {
                finish(isStored ? OathResult<void>() : std::unexpected(OathError{.kind = OathError::Kind::PasswordNotSaved}));
            });
        }
    };
    const QString queue = device->queue();
    PcscWorkerPool::instance().submit(queue, [this, device = std::move(device), operation = std::move(operation), finish, store] {
        const OathResult<void> done = operation(*device.get());
        if (done) {
            m_deviceManager.readCredentials(*device.get());
        }
        QMetaObject::invokeMethod(this, [finish, store, done, requiresPassword = device->requiresPassword()] {
            if (done) {
                store(requiresPassword);
            } else {
                finish(done);
            }
        }, Qt::QueuedConnection);
    }, PcscOperationPriority::UserInteraction);
    return promise->future();
}

} // namespace Daemon
} // namespace YubiKeyOath
