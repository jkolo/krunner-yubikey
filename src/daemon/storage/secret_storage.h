/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../utils/secure_memory.h"

#include <QFuture>
#include <QString>
#include <QThread>

#include <functional>
#include <optional>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Keeps the passwords of the keys and the token of the portal in KWallet
 *
 * Opening the wallet can take any length of time, because the user may have to enter its password. So a thread of its own
 * does everything, one thing after the other. The methods only tell it what to do. They can be called in any thread.
 */
class SecretStorage
{
public:
    /// Who wants something from the wallet
    enum class Caller {
        User,    ///< The user has asked for something that needs it
        Daemon,  ///< Nobody waits for it. If the user has refused to open the wallet, they are not asked again.
    };

    SecretStorage();
    /// Waits until everything is stored
    ~SecretStorage();
    Q_DISABLE_COPY_MOVE(SecretStorage)

    /// @return The password, or an empty one if there is none or the wallet stays closed
    [[nodiscard]] QFuture<SecureMemory::SecureString> loadPassword(const QString &deviceId, Caller caller);

    /// @return Whether KWallet has the password now
    [[nodiscard]] QFuture<bool> savePassword(const QString &deviceId, const QString &password, Caller caller);

    /// If the wallet stays closed, the password is removed as soon as it gets opened for something else. But it stays in the
    /// wallet if that does not happen before the daemon ends.
    void removePassword(const QString &deviceId, Caller caller);

    /**
     * @brief Loads the token with which the portal does not ask the user for permission again
     * @return The token, which is empty if there is none, or nothing if the wallet stays closed
     */
    [[nodiscard]] QFuture<std::optional<SecureMemory::SecureString>> loadRestoreToken(Caller caller);

    /// @param token replaces the stored one. If it is empty, the stored one is removed.
    void saveRestoreToken(const QString &token, Caller caller);

private:
    class Wallet;

    /// Lets the thread call this function after everything else that it has to do
    template<typename T>
    QFuture<T> run(std::function<T(Wallet &)> function);

    QThread m_thread;
    Wallet *m_wallet;  ///< Lives in m_thread, which destroys it
};

} // namespace Daemon
} // namespace YubiKeyOath
