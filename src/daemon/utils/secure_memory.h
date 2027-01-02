/*
 * SPDX-FileCopyrightText: 2025 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>

#include <utility>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Utilities for secure memory handling of sensitive data
 *
 * Passwords stay in memory for a shorter time with it. It does not reach all copies: Qt, D-Bus and KWallet make their
 * own, and a string that somebody else still uses is left as it is.
 */
class SecureMemory
{
public:
    SecureMemory() = delete;

    /// Overwrites a string with zeros before it becomes empty
    static void wipeString(QString &str);

    /// A password or another secret, which is wiped at the end
    class SecureString
    {
    public:
        SecureString() = default;
        explicit SecureString(QString str) : m_data(std::move(str)) {}
        ~SecureString() {
            SecureMemory::wipeString(m_data);
        }

        SecureString(const SecureString &) = delete;
        SecureString &operator=(const SecureString &) = delete;

        SecureString(SecureString &&other) noexcept : m_data(std::move(other.m_data)) {}
        SecureString &operator=(SecureString &&other) noexcept {
            if (this != &other) {
                SecureMemory::wipeString(m_data);
                m_data = std::move(other.m_data);
            }
            return *this;
        }

        const QString &data() const { return m_data; }
        bool isEmpty() const { return m_data.isEmpty(); }

    private:
        QString m_data;
    };
};

} // namespace Daemon
} // namespace YubiKeyOath
