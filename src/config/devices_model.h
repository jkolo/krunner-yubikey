/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "shared/types/managed_objects.h"

#include <QAbstractListModel>
#include <QDBusConnection>
#include <QDBusError>
#include <QList>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <functional>

class QDBusMessage;

namespace YubiKeyOath {
namespace Config {

/**
 * @brief The keys that the daemon knows, and what the user can do with them
 *
 * The daemon is asked over D-Bus and never waited for. It starts if it does not run yet.
 */
class DevicesModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(bool isReady READ isReady NOTIFY stateChanged)
    Q_PROPERTY(bool isUnavailable READ isUnavailable NOTIFY stateChanged)
    Q_PROPERTY(bool isOutdated READ isOutdated NOTIFY stateChanged)

public:
    enum class State {
        Loading,
        Ready,
        Unavailable,  ///< The daemon does not run or does not answer
    };
    Q_ENUM(State)  // for messages of the tests

    enum Role {
        PathRole = Qt::UserRole + 1,  ///< What the methods below know the key by
        NameRole,
        IconNameRole,
        StatusRole,             ///< A text for the user
        IsConnectedRole,
        NeedsPasswordRole,      ///< The user has to enter the password
        HasPasswordRole,
        CanChangePasswordRole,  ///< or set one
        IsBusyRole,             ///< One of the methods below has not finished yet. A second one would not do anything.
        ProblemRole,            ///< What went wrong the last time, as a text for the user
        IsWarningRole,          ///< It did what it should in spite of the problem
    };

    explicit DevicesModel(QDBusConnection connection, QObject *parent = nullptr);

    [[nodiscard]] State state() const { return m_state; }
    [[nodiscard]] bool isReady() const { return m_state == State::Ready; }
    [[nodiscard]] bool isUnavailable() const { return m_state == State::Unavailable; }
    /// @return Whether the daemon is still the one from before an update. This window does not know how to talk to it.
    [[nodiscard]] bool isOutdated() const;

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    /// Asks the daemon again for everything
    Q_INVOKABLE void reload();
    Q_INVOKABLE void setName(const QString &path, const QString &name);
    /// Removes what the daemon knows about the key, also its password. The key itself stays as it is.
    Q_INVOKABLE void forget(const QString &path);
    Q_INVOKABLE void enterPassword(const QString &path, const QString &password);
    /// @param newPassword Nothing removes the password
    Q_INVOKABLE void changePassword(const QString &path, const QString &oldPassword, const QString &newPassword);
    Q_INVOKABLE void dismissProblem(const QString &path);

Q_SIGNALS:
    void stateChanged();
    /// One of the methods has come to its end. The roles already tell its problem, but the new state of the key can still follow.
    /// @param isDone Whether it did what it should, if only with a warning
    void finished(const QString &path, bool isDone);

private:
    struct Key {
        QString path;
        QVariantMap properties;  ///< of both interfaces, which have no name in common
        bool isBusy = false;
        QString problem;
        bool isWarning = false;
    };

    // QtDBus calls these
    Q_SLOT void onManagerProperties(const QVariantMap &properties);
    Q_SLOT void onNoManagerProperties(const QDBusError &error);
    Q_SLOT void onObjects(const ManagedObjectMap &objects);
    Q_SLOT void onNoAnswer(const QDBusError &error);
    Q_SLOT void onInterfacesAdded(const QDBusObjectPath &path, const InterfacePropertiesMap &interfaces);
    Q_SLOT void onInterfacesRemoved(const QDBusObjectPath &path);
    Q_SLOT void onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated,
                                    const QDBusMessage &signal);

    void onOwnerChanged(const QString &newOwner);
    void setState(State state);
    void setKeys(const QList<Key> &keys);
    [[nodiscard]] static Key keyOf(const QDBusObjectPath &path, const InterfacePropertiesMap &interfaces);
    [[nodiscard]] Key *find(const QString &path);
    void emitChanged(const Key &key);

    /// Starts an operation, unless another one of this key still runs
    /// @param check called after the daemon has done it. It can still find a problem.
    void run(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments,
             const std::function<void(Key &)> &check = {});

    QDBusConnection m_connection;
    QList<Key> m_keys;
    State m_state = State::Loading;
    uint m_apiVersion = 0;
    QTimer m_minute;  ///< "15 minutes ago" gets out of date
};

} // namespace Config
} // namespace YubiKeyOath
