/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QThread>

#include <atomic>

/**
 * @brief Stands in for the KWallet service
 *
 * PrivateSession::offer() calls the slots in another thread than the one of the test.
 */
class FakeWallet : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KWallet")

public:
    static inline const QString SERVICE = QStringLiteral("org.kde.kwalletd6");
    static inline const QString PATH = QStringLiteral("/modules/kwalletd6");
    static inline const QString INTERFACE = QStringLiteral("org.kde.KWallet");

    std::atomic<int> msToOpen = 0;
    std::atomic<int> timesOpened = 0;
    std::atomic<int> validHandle = 1;  ///< a wallet that was closed gets a new one, and nobody can open -1

    /// From now on, KWallet waits for the password of the wallet, which the user has not entered yet
    void lock()
    {
        m_locked = true;
        ++validHandle;
    }
    void unlock() { m_locked = false; }
    [[nodiscard]] bool isLocked() const { return m_locked; }
    /// From now on, the user closes the window that asks for the password of the wallet
    void stayClosed() { validHandle = -1; }
    /// The user has opened the wallet for another program
    void openForOthers()
    {
        validHandle = 1;
        m_isOpenForOthers = true;
    }
    /// From now on, nothing can be stored any more
    void refuse() { m_refuses = true; }

    [[nodiscard]] QString password(const QString &entry) const
    {
        const QMutexLocker locker(&m_mutex);
        return m_passwords.value(entry);
    }
    void setPassword(const QString &entry, const QString &password)
    {
        const QMutexLocker locker(&m_mutex);
        m_passwords.insert(entry, password);
        m_folderExists = true;
    }
    /// The folder with the passwords is gone, too. Everybody can open the wallet again.
    void clear()
    {
        const QMutexLocker locker(&m_mutex);
        if (validHandle < 0) {
            validHandle = 1;
        }
        m_isOpenForOthers = false;
        m_passwords.clear();
        m_folderExists = false;
        m_locked = false;
        m_refuses = false;
    }

public Q_SLOTS:
    bool isEnabled() const { return true; }
    QString localWallet() const { return QStringLiteral("wallet"); }
    int open(const QString &, qlonglong, const QString &)
    {
        ++timesOpened;
        QThread::msleep(msToOpen);
        while (m_locked && !QThread::currentThread()->isInterruptionRequested()) {
            QThread::msleep(10);
        }
        return validHandle;
    }
    bool isOpen(int handle) const { return handle > 0 && handle == validHandle; }
    bool isOpen(const QString &) const { return m_isOpenForOthers; }
    int close(int, bool, const QString &) const { return 0; }
    bool hasFolder(int handle, const QString &, const QString &) const { return isOpen(handle) && m_folderExists; }
    bool createFolder(int handle, const QString &, const QString &)
    {
        m_folderExists = m_folderExists || isOpen(handle);
        return isOpen(handle);
    }
    QString readPassword(int handle, const QString &, const QString &entry, const QString &) const
    {
        return hasFolder(handle, {}, {}) ? password(entry) : QString();
    }
    int writePassword(int handle, const QString &, const QString &entry, const QString &value, const QString &)
    {
        if (m_refuses || !hasFolder(handle, {}, {})) {
            return -1;
        }
        setPassword(entry, value);
        return 0;
    }
    int removeEntry(int handle, const QString &, const QString &entry, const QString &)
    {
        const QMutexLocker locker(&m_mutex);
        return isOpen(handle) && m_passwords.remove(entry) ? 0 : -1;
    }

private:
    mutable QMutex m_mutex;
    QHash<QString, QString> m_passwords;
    std::atomic<bool> m_folderExists = false;
    std::atomic<bool> m_locked = false;
    std::atomic<bool> m_refuses = false;
    std::atomic<bool> m_isOpenForOthers = false;
};
