/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <atomic>
#include <mutex>
#include <optional>

/**
 * @brief Stands in for xdg-desktop-portal, which types for other programs if the user permits it
 *
 * It answers sooner than the real one: the answer is there before the call has returned.
 */
class FakePortal : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.RemoteDesktop")

public:
    static inline const QString SERVICE = QStringLiteral("org.freedesktop.portal.Desktop");
    static inline const QString PATH = QStringLiteral("/org/freedesktop/portal/desktop");

    enum class User { Permits, Refuses, Hesitates };

    /// What the user says when asked for permission
    std::atomic<User> user = User::Permits;
    std::atomic<int> timesAsked = 0;
    std::atomic<int> sessionsStarted = 0;
    std::atomic<bool> isBroken = false;  ///< Every request fails

    /// The answer of a user who has hesitated until now
    void decide(User decision);
    /// The user has permitted it earlier
    void addToken(const QString &token);

    [[nodiscard]] QString typed() const;
    [[nodiscard]] bool isAnyKeyPressed() const;
    [[nodiscard]] int openSessions() const;

    /// @return Paths that were given to more than one session. Who closes the first one late hits the other one.
    [[nodiscard]] QStringList usedAgain() const;

    /// Ends all sessions. The real portal tells the programs if the user has ended it, but not if it has crashed.
    void endSessions(bool tellPrograms);

    void clear();

Q_SIGNALS:
    void characterTyped();

public Q_SLOTS:
    // NOLINTBEGIN(readability-identifier-naming) - the names are those of the portal
    QDBusObjectPath CreateSession(const QVariantMap &options);
    QDBusObjectPath SelectDevices(const QDBusObjectPath &session, const QVariantMap &options);
    QDBusObjectPath Start(const QDBusObjectPath &session, const QString &parentWindow, const QVariantMap &options);
    void NotifyKeyboardKeysym(const QDBusObjectPath &session, const QVariantMap &options, int keysym, uint state);
    // NOLINTEND(readability-identifier-naming)

private:
    struct Session {
        QString program;
        uint devices = 0;
        QString restoreToken;
        bool isPermissionKept = false;
        bool isStarted = false;
    };
    struct Question {
        QString request;
        QString session;
    };

    /// @return Path of the request, whose answer comes with a signal
    QString requestPath(const QVariantMap &options) const;
    void respond(const QString &program, const QString &request, uint response, const QVariantMap &results = {});
    void start(const Question &question);
    void refuse(const Question &question);

    mutable std::mutex m_mutex;
    QHash<QString, Session> m_sessions;  ///< by path
    QSet<QString> m_paths;
    QStringList m_usedAgain;
    QSet<QString> m_tokens;
    std::optional<Question> m_question;
    QString m_typed;
    QSet<int> m_pressed;
    int m_lastToken = 0;
};

/// The object of a session, with which a program can end it
class FakePortalSession : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Session")

public:
    using QObject::QObject;

public Q_SLOTS:
    // NOLINTNEXTLINE(readability-identifier-naming) - the name is the one of the portal
    void Close() { Q_EMIT closed(); }

Q_SIGNALS:
    void closed();
};
