/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "secret_storage.h"
#include "../logging_categories.h"

#include <kwallet.h>
#include <QCoreApplication>
#include <QDebug>
#include <QDateTime>

namespace YubiKeyOath {
namespace Daemon {

SecretStorage::SecretStorage(QObject *parent)
    : QObject(parent)
    , m_wallet(nullptr)
{
    qCDebug(SecretStorageLog) << "Initialized";
}

SecretStorage::~SecretStorage()
{
    if (m_wallet) {
        delete m_wallet;
        m_wallet = nullptr;
    }
}

SecureMemory::SecureString SecretStorage::loadPasswordSync(const QString &deviceId)
{
    qCDebug(SecretStorageLog) << "Loading password synchronously from KWallet for device:" << deviceId;

    if (deviceId.isEmpty()) {
        qCWarning(SecretStorageLog) << "Device ID is empty";
        return {};
    }

    // Ensure wallet is open and folder is set
    const QMutexLocker locker(&m_walletMutex);
    if (!ensureWalletOpen()) {
        qCWarning(SecretStorageLog) << "Could not open KWallet";
        return {};
    }

    // Read password for this device
    QString password;
    const QString key = passwordKey(deviceId);
    if (m_wallet->readPassword(key, password) == 0) {
        qCDebug(SecretStorageLog) << "Password loaded from KWallet for key:" << key << ", empty:" << password.isEmpty();
    } else {
        qCDebug(SecretStorageLog) << "No password found in KWallet for key:" << key;
        password = QString();
    }

    // Wrap in SecureString for automatic memory wiping
    return SecureMemory::SecureString(std::move(password));
}

bool SecretStorage::savePassword(const QString &password, const QString &deviceId)
{
    qCDebug(SecretStorageLog) << "Saving password to KWallet for device:" << deviceId;

    if (deviceId.isEmpty()) {
        qCWarning(SecretStorageLog) << "Device ID is empty, cannot save password";
        return false;
    }

    // Ensure wallet is open and folder is set
    const QMutexLocker locker(&m_walletMutex);
    if (!ensureWalletOpen()) {
        qCWarning(SecretStorageLog) << "Could not open wallet for saving";
        return false;
    }

    // Write password with device-specific key
    const QString key = passwordKey(deviceId);
    if (m_wallet->writePassword(key, password) == 0) {
        qCDebug(SecretStorageLog) << "Password saved to KWallet with key:" << key;
        return true;
    }

    qCWarning(SecretStorageLog) << "Failed to save password to KWallet";
    return false;
}


bool SecretStorage::ensureWalletOpen()
{
    // createFolder() only does something if the folder is missing. The user can remove it at any time.
    const auto selectFolder = [this] {
        return m_wallet->createFolder(walletFolder()) && m_wallet->setFolder(walletFolder());
    };

    if (m_wallet) {
        QCoreApplication::removePostedEvents(m_wallet, QEvent::MetaCall);  // Signals that it never gets, see below
        if (selectFolder()) {
            return true;
        }
        // KWallet can close the wallet at any time (TASK-033). isOpen() cannot tell, because the
        // KWallet library learns about it from an event.
        qCDebug(SecretStorageLog) << "Wallet was closed - opening it again";
        delete m_wallet;
    }

    using namespace KWallet;
    m_wallet = Wallet::openWallet(Wallet::LocalWallet(), 0, Wallet::Synchronous);
    if (!m_wallet || !m_wallet->isOpen()) {
        qCWarning(SecretStorageLog) << "Could not open wallet";
        return false;
    }

    // Events of the KWallet library would change the object in the thread that has opened the wallet,
    // while another thread uses it. An object without a thread does not get its events.
    m_wallet->moveToThread(nullptr);

    if (!selectFolder()) {
        qCWarning(SecretStorageLog) << "Failed to set wallet folder";
        return false;
    }

    return true;
}

bool SecretStorage::removePassword(const QString &deviceId)
{
    qCDebug(SecretStorageLog) << "Removing password for device:" << deviceId;

    const QMutexLocker locker(&m_walletMutex);
    if (!ensureWalletOpen()) {
        return false;
    }

    QString const key = passwordKey(deviceId);
    int const result = m_wallet->removeEntry(key);

    if (result == 0) {
        qCDebug(SecretStorageLog) << "Password removed successfully for:" << deviceId;
        return true;
    } else {
        qCWarning(SecretStorageLog) << "Failed to remove password for:" << deviceId;
        return false;
    }
}

SecureMemory::SecureString SecretStorage::loadRestoreToken()
{
    qCDebug(SecretStorageLog) << "Loading portal restore token from KWallet";
    // Keep the token wrapped in SecureString end-to-end (it auto-wipes on destruction).
    // The portal restore token is a reusable credential that auto-approves global
    // keystroke injection, so it must not leak into a plain QString (TASK-033).
    return loadPasswordSync(QString::fromLatin1(PORTAL_TOKEN_KEY));
}

bool SecretStorage::saveRestoreToken(const QString &token)
{
    qCDebug(SecretStorageLog) << "Saving portal restore token to KWallet";
    return savePassword(token, QString::fromLatin1(PORTAL_TOKEN_KEY));
}

bool SecretStorage::removeRestoreToken()
{
    qCDebug(SecretStorageLog) << "Removing portal restore token from KWallet";
    return removePassword(QString::fromLatin1(PORTAL_TOKEN_KEY));
}

} // namespace Daemon
} // namespace YubiKeyOath
