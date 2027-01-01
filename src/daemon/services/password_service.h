/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../oath_error.h"
#include "../storage/secret_storage.h"

#include <QFuture>
#include <QHash>
#include <QObject>
#include <QString>

#include <functional>

namespace YubiKeyOath {
namespace Daemon {

class OathDatabase;
class OathDevice;
class OathDeviceManager;

/**
 * @brief Changes the passwords of keys and keeps them in KWallet
 *
 * For the main thread. Nothing here waits for a key or for the wallet.
 */
class PasswordService : public QObject
{
    Q_OBJECT

public:
    PasswordService(OathDeviceManager &deviceManager, OathDatabase &database, SecretStorage &secretStorage, QObject *parent = nullptr);

    /// Gives a key that was just plugged in the password from KWallet, if there is one, and then reads its accounts
    void unlock(OathDevice &device);

    /**
     * @brief Uses and stores a password if the key accepts it
     * @return Success also if the key has no password. With PasswordNotSaved, the key works until it is unplugged.
     */
    [[nodiscard]] QFuture<OathResult<void>> savePassword(const QString &deviceId, const QString &password);

    /**
     * @param newPassword is empty to remove the password
     * @return With PasswordNotSaved, the key has the new password nevertheless.
     */
    [[nodiscard]] QFuture<OathResult<void>> changePassword(const QString &deviceId, const QString &oldPassword,
                                                           const QString &newPassword);

    /// Removes the password from KWallet. What is still going on for this key does not store it again.
    void forgetPassword(const QString &deviceId, SecretStorage::Caller caller);

private:
    /// Does something with the key in a worker, and then stores the password that the key has
    QFuture<OathResult<void>> run(const QString &deviceId, const QString &password,
                                  std::function<OathResult<void>(OathDevice &)> operation);

    OathDeviceManager &m_deviceManager;
    OathDatabase &m_database;
    SecretStorage &m_secretStorage;
    QHash<QString, int> m_timesForgotten;  ///< For each key
};

} // namespace Daemon
} // namespace YubiKeyOath
