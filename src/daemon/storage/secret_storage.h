/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../utils/secure_memory.h"

#include <QFuture>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QThreadPool>

// Forward declarations for KDE classes (must be outside namespace)
namespace KWallet
{
class Wallet;
}

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Manages secure secret storage using KWallet
 *
 * Single Responsibility: Handle secret persistence in KWallet (passwords, tokens)
 *
 * The methods can be called in any thread. They wait for each other, also while KWallet asks the user to unlock it.
 */
class SecretStorage : public QObject
{
    Q_OBJECT

public:
    explicit SecretStorage(QObject *parent = nullptr);
    ~SecretStorage() override;

    /**
     * @brief Loads password from KWallet synchronously
     * @param deviceId Unique device identifier (YubiKey device ID)
     * @return SecureString with password (automatically wiped from memory on destruction)
     *
     * Returns SecureString that will automatically wipe password from memory
     * when it goes out of scope. Empty SecureString if password not found.
     * Virtual to allow mocking in tests.
     */
    virtual SecureMemory::SecureString loadPasswordSync(const QString &deviceId);

    /**
     * @brief Saves password to KWallet
     * @param password Password to save
     * @param deviceId Unique device identifier (YubiKey device ID)
     * @return true if successful
     * Virtual to allow mocking in tests.
     */
    virtual bool savePassword(const QString &password, const QString &deviceId);

    /**
     * @brief Removes password for device from KWallet
     * @param deviceId Device ID to remove password for
     * @return true if successful
     * Virtual to allow mocking in tests.
     */
    virtual bool removePassword(const QString &deviceId);

    /**
     * @brief Loads the token with which the portal does not ask the user for permission again
     *
     * A thread of its own does it, because KWallet may have to ask the user for the password of the wallet.
     *
     * @return The token, empty if there is none
     */
    [[nodiscard]] QFuture<SecureMemory::SecureString> loadRestoreToken();

    /// Saves the token for the next time, also in the other thread. An empty one is forgotten.
    void saveRestoreToken(const QString &token);

private:
    KWallet::Wallet *m_wallet = nullptr;
    QMutex m_walletMutex;  // Protects m_wallet

    // Helper methods for constants (to avoid QStringLiteral macro issues)
    static QString walletFolder() { return QStringLiteral("YubiKey OATH Application"); }
    static QString passwordKey(const QString &deviceId) {
        return QStringLiteral("yubikey_") + deviceId;
    }

    // Portal restore token key (PortalKeyboard needs it to type without another question to the user)
    static constexpr const char* PORTAL_TOKEN_KEY = "portal_restore_token";

    /// Needs m_walletMutex locked
    bool ensureWalletOpen();

    QThreadPool m_thread;  ///< Has only one, so what comes later overwrites what was earlier
};

} // namespace Daemon
} // namespace YubiKeyOath
