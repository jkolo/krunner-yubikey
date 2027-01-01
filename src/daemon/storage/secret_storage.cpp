/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "secret_storage.h"
#include "../logging_categories.h"

#include <kwallet.h>

#include <QMetaObject>
#include <QObject>
#include <QPromise>

#include <memory>
#include <optional>
#include <set>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

namespace {

// Users have these names in their wallets, so they never change
const QString FOLDER = QStringLiteral("YubiKey OATH Application");
const QString RESTORE_TOKEN = QStringLiteral("yubikey_portal_restore_token");

QString entryOf(const QString &deviceId)
{
    return QStringLiteral("yubikey_") + deviceId;
}

} // namespace

/**
 * @brief The wallet as the thread sees it
 *
 * The KWallet library uses one D-Bus object for the whole process, so all calls of it have to come from this thread. The
 * library also needs the event loop there, because it gets signals from KWallet.
 */
class SecretStorage::Wallet : public QObject
{
public:
    /// @return An empty value if there is none, or nothing if the wallet stays closed
    std::optional<SecureMemory::SecureString> load(const QString &entry, Caller caller)
    {
        if (!open(caller)) {
            return std::nullopt;
        }
        QString value;
        if (m_wallet->readPassword(entry, value) != 0) {
            return SecureMemory::SecureString();
        }
        return SecureMemory::SecureString(std::move(value));
    }

    bool save(const QString &entry, const QString &value, Caller caller)
    {
        if (!open(caller) || m_wallet->writePassword(entry, value) != 0) {
            qCWarning(SecretStorageLog) << "Could not store" << entry;
            return false;
        }
        return true;
    }

    void remove(const QString &entry, Caller caller)
    {
        m_toRemove.insert(entry);
        if (!open(caller)) {
            qCWarning(SecretStorageLog) << "Could not remove" << entry << "yet";
        }
    }

private:
    /// Opens the wallet if it is not open, and removes what is still to be removed
    bool open(Caller caller)
    {
        if (!isOpen() && !openAgain(caller)) {
            return false;
        }
        for (const QString &entry : std::exchange(m_toRemove, {})) {
            m_wallet->removeEntry(entry);  // which fails if there is none
        }
        return true;
    }

    /// KWallet can close the wallet at any time, and the library only learns about it later.
    bool isOpen()
    {
        // createFolder() only does something if the folder is missing. The user can remove it at any time.
        return m_wallet && m_wallet->createFolder(FOLDER) && m_wallet->setFolder(FOLDER);
    }

    bool openAgain(Caller caller)
    {
        using WalletOfUser = KWallet::Wallet;
        m_wallet.reset();
        if (m_isRefused && caller == Caller::Daemon && !WalletOfUser::isOpen(WalletOfUser::LocalWallet())) {
            return false;
        }
        m_wallet.reset(WalletOfUser::openWallet(WalletOfUser::LocalWallet(), 0, WalletOfUser::Synchronous));
        m_isRefused = !m_wallet;
        if (!isOpen()) {
            qCWarning(SecretStorageLog) << "Could not open the wallet";
            return false;
        }
        return true;
    }

    std::unique_ptr<KWallet::Wallet> m_wallet;
    bool m_isRefused = false;  ///< The user did not want to open the wallet when they were asked the last time
    std::set<QString> m_toRemove;
};

SecretStorage::SecretStorage()
    : m_wallet(new Wallet)
{
    m_thread.setObjectName(QStringLiteral("wallet"));
    m_wallet->moveToThread(&m_thread);
    QObject::connect(&m_thread, &QThread::finished, m_wallet, &QObject::deleteLater);
    m_thread.start();
}

SecretStorage::~SecretStorage()
{
    // Not directly, because that would leave out what the thread still has to do
    QMetaObject::invokeMethod(m_wallet, [this] { m_thread.quit(); }, Qt::QueuedConnection);
    m_thread.wait();
}

template<typename T>
QFuture<T> SecretStorage::run(std::function<T(Wallet &)> function)
{
    QPromise<T> promise;
    promise.start();
    QFuture<T> result = promise.future();
    QMetaObject::invokeMethod(m_wallet, [wallet = m_wallet, function = std::move(function), promise = std::move(promise)] mutable {
        promise.addResult(function(*wallet));
        promise.finish();
    }, Qt::QueuedConnection);
    return result;
}

QFuture<SecureMemory::SecureString> SecretStorage::loadPassword(const QString &deviceId, Caller caller)
{
    return run<SecureMemory::SecureString>([deviceId, caller](Wallet &wallet) {
        return wallet.load(entryOf(deviceId), caller).value_or(SecureMemory::SecureString());
    });
}

QFuture<bool> SecretStorage::savePassword(const QString &deviceId, const QString &password, Caller caller)
{
    return run<bool>([deviceId, password, caller](Wallet &wallet) { return wallet.save(entryOf(deviceId), password, caller); });
}

void SecretStorage::removePassword(const QString &deviceId, Caller caller)
{
    QMetaObject::invokeMethod(m_wallet, [wallet = m_wallet, deviceId, caller] { wallet->remove(entryOf(deviceId), caller); },
                              Qt::QueuedConnection);
}

QFuture<std::optional<SecureMemory::SecureString>> SecretStorage::loadRestoreToken(Caller caller)
{
    return run<std::optional<SecureMemory::SecureString>>([caller](Wallet &wallet) { return wallet.load(RESTORE_TOKEN, caller); });
}

void SecretStorage::saveRestoreToken(const QString &token, Caller caller)
{
    QMetaObject::invokeMethod(m_wallet, [wallet = m_wallet, token, caller] {
        if (token.isEmpty()) {
            wallet->remove(RESTORE_TOKEN, caller);
        } else {
            wallet->save(RESTORE_TOKEN, token, caller);
        }
    }, Qt::QueuedConnection);
}

} // namespace Daemon
} // namespace YubiKeyOath
