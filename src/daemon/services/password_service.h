/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../oath_error.h"

#include <QObject>
#include <QString>

namespace YubiKeyOath {
namespace Daemon {

// Forward declarations
class OathDatabase;
class OathDevice;
class OathDeviceManager;
class SecretStorage;

/**
 * @brief Changes the passwords of keys and keeps them in KWallet
 *
 * The methods wait for the key and for the wallet, so they are called in workers.
 */
class PasswordService : public QObject
{
    Q_OBJECT

public:
    explicit PasswordService(OathDeviceManager *deviceManager,
                            OathDatabase *database,
                            SecretStorage *secretStorage,
                            QObject *parent = nullptr);

    ~PasswordService() override = default;

    /**
     * @brief Uses and stores a password if the key accepts it
     * @return Success also if the key has no password. With PasswordNotSaved, the key works until it is unplugged.
     */
    [[nodiscard]] OathResult<void> savePassword(const QString &deviceId, const QString &password);

    /**
     * @param newPassword is empty to remove the password
     * @return With PasswordNotSaved, the key has the new password nevertheless.
     */
    [[nodiscard]] OathResult<void> changePassword(const QString &deviceId,
                                                  const QString &oldPassword,
                                                  const QString &newPassword);

private:
    /// Stores the password that the key has now, and reads its credentials with it
    OathResult<void> storePassword(OathDevice &device, const QString &password);

    /**
     * @brief Stores whether the device has a password, or forgets that password if the device was forgotten
     *
     * The methods above run in workers, but only the thread that opened the database may use it.
     */
    void setRequiresPassword(const QString &deviceId, bool requiresPassword);

    OathDeviceManager *m_deviceManager;  // Not owned
    OathDatabase *m_database;            // Not owned
    SecretStorage *m_secretStorage;         // Not owned
};

} // namespace Daemon
} // namespace YubiKeyOath
