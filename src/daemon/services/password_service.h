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
 * The methods wait for the key and for the wallet, so they are called in workers, in the queue that queueOf() tells.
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
     * @return Name of a queue in PcscWorkerPool that is not the one of the key. KWallet can wait for the user for any length of
     *         time, and until then the key has to go on working.
     */
    [[nodiscard]] static QString queueOf(const QString &deviceId) { return deviceId + QStringLiteral("/password"); }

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
    /// Reads the credentials of the key with the password that it has now, and stores that password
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
