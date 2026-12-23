/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "daemon/storage/secret_storage.h"
#include <QObject>
#include <QString>
#include <QMap>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Mock implementation of SecretStorage for testing
 *
 * Provides in-memory password storage without requiring KWallet.
 * Inherits from SecretStorage to be compatible with services.
 *
 * Usage:
 * @code
 * MockSecretStorage storage;
 * storage.savePassword("password123", "device1");
 * auto password = storage.loadPasswordSync("device1");
 * QCOMPARE(password.toString(), "password123");
 * @endcode
 */
class MockSecretStorage : public SecretStorage {
    Q_OBJECT

public:
    explicit MockSecretStorage(QObject *parent = nullptr)
        : SecretStorage(parent)
    {}

    // ========== SecretStorage Interface ==========

    /**
     * @brief Loads password from in-memory storage
     * @param deviceId Device identifier
     * @return SecureString with password (empty if not found)
     */
    SecureMemory::SecureString loadPasswordSync(const QString &deviceId) override {
        if (m_passwords.contains(deviceId)) {
            return SecureMemory::SecureString(m_passwords.value(deviceId));
        }
        return SecureMemory::SecureString();
    }

    /**
     * @brief Saves password to in-memory storage
     * @param password Password to save
     * @param deviceId Device identifier
     * @return Configured result (default: true)
     */
    bool savePassword(const QString &password, const QString &deviceId) override {
        if (m_savePasswordResult) {
            m_passwords[deviceId] = password;
        }
        return m_savePasswordResult;
    }

    /**
     * @brief Removes password from in-memory storage
     * @param deviceId Device identifier
     * @return Whether there was a password
     */
    bool removePassword(const QString &deviceId) override { return m_passwords.remove(deviceId) > 0; }

    // ========== Test Helper Methods ==========

    /**
     * @brief Sets return value for savePassword()
     */
    void setSavePasswordResult(bool result) {
        m_savePasswordResult = result;
    }

    /**
     * @brief Checks if password was saved for device
     */
    bool wasPasswordSaved(const QString &deviceId) const {
        return m_passwords.contains(deviceId);
    }

    /**
     * @brief Directly sets password (for test setup)
     */
    void setPassword(const QString &deviceId, const QString &password) {
        m_passwords[deviceId] = password;
    }

    /**
     * @brief Checks if device has password stored
     */
    bool hasPassword(const QString &deviceId) const {
        return m_passwords.contains(deviceId);
    }

    /**
     * @brief Gets stored password (for verification)
     * WARNING: Returns raw password - use only in tests!
     */
    QString getStoredPassword(const QString &deviceId) const {
        return m_passwords.value(deviceId);
    }

private:
    QMap<QString, QString> m_passwords;
    bool m_savePasswordResult = true;
};

} // namespace Daemon
} // namespace YubiKeyOath
