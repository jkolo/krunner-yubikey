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
    std::atomic<int> validHandle = 1;  ///< a wallet that was closed gets a new one
    std::atomic<bool> folderExists = false;

    [[nodiscard]] QString password(const QString &entry) const
    {
        const QMutexLocker locker(&m_mutex);
        return m_passwords.value(entry);
    }
    void setPassword(const QString &entry, const QString &password)
    {
        const QMutexLocker locker(&m_mutex);
        m_passwords.insert(entry, password);
        folderExists = true;
    }
    void clear()
    {
        const QMutexLocker locker(&m_mutex);
        m_passwords.clear();
        folderExists = false;
    }

public Q_SLOTS:
    bool isEnabled() const { return true; }
    QString localWallet() const { return QStringLiteral("wallet"); }
    int open(const QString &, qlonglong, const QString &)
    {
        QThread::msleep(msToOpen);
        ++timesOpened;
        return validHandle;
    }
    bool isOpen(int handle) const { return handle == validHandle; }
    int close(int, bool, const QString &) const { return 0; }
    bool hasFolder(int handle, const QString &, const QString &) const { return isOpen(handle) && folderExists; }
    bool createFolder(int handle, const QString &, const QString &)
    {
        folderExists = folderExists || isOpen(handle);
        return isOpen(handle);
    }
    QString readPassword(int handle, const QString &, const QString &entry, const QString &) const
    {
        return hasFolder(handle, {}, {}) ? password(entry) : QString();
    }
    int writePassword(int handle, const QString &, const QString &entry, const QString &value, const QString &)
    {
        if (!hasFolder(handle, {}, {})) {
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
};
