/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVariantMap>

#include <algorithm>
#include <atomic>
#include <mutex>

/**
 * @brief Stands in for Plasma, which shows the notifications of other programs
 *
 * PrivateSession::offer() calls the slots in another thread than the one of the test.
 */
class FakeNotifications : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")

public:
    static inline const QString SERVICE = QStringLiteral("org.freedesktop.Notifications");
    static inline const QString PATH = QStringLiteral("/org/freedesktop/Notifications");

    struct Notification {
        uint id = 0;
        QString event;
        QString title;
        QString text;
        QString icon;
        QStringList buttons;  ///< their names, each followed by its label
        int urgency = -1;
        bool isPersistent = false;
    };

    std::atomic<int> msToAnswer = 0;  ///< until a program learns the number of its notification
    std::atomic<int> msToClose = 0;

    [[nodiscard]] QList<Notification> open() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_open;
    }
    /// The texts of all notifications, also of the updates
    [[nodiscard]] QStringList texts() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_texts;
    }

    /// Waits until this program knows the numbers of its notifications. A notification is open a little earlier, but without
    /// its number, KNotification cannot close it. Another program knows them, too, when it has answered a later call.
    static void tellNumbers()
    {
        QDBusConnection::sessionBus().call(QDBusMessage::createMethodCall(SERVICE, PATH, SERVICE, QStringLiteral("GetCapabilities")));
        for (int round = 0; round < 5; ++round) {  // The answers are here, but Qt needs up to two rounds to pass them on
            QCoreApplication::processEvents();
        }
    }

    /// The user clicks a button of the last notification
    void click(const QString &label)
    {
        const Notification notification = open().last();
        const qsizetype button = notification.buttons.indexOf(label);
        emitSignal(QStringLiteral("ActionInvoked"), {notification.id, notification.buttons.at(button - 1)});
    }
    /// The user closes the last notification
    void dismiss() { close(open().last().id, 2); }

    void clear()
    {
        const std::scoped_lock lock(m_mutex);
        m_open.clear();
        m_texts.clear();
        m_lastContent.clear();
        msToAnswer = 0;
        msToClose = 0;
    }

public Q_SLOTS:
    // NOLINTBEGIN(readability-identifier-naming) - the names are those of the specification
    QStringList GetCapabilities()
    {
        QThread::msleep(msToAnswer);
        return {QStringLiteral("actions"), QStringLiteral("body"), QStringLiteral("body-markup"), QStringLiteral("persistence")};
    }
    uint Notify(const QString &, uint replacesId, const QString &icon, const QString &title, const QString &body,
                const QStringList &actions, const QVariantMap &hints, int timeout)
    {
        {
            const std::scoped_lock lock(m_mutex);
            // Plasma does the same (libnotificationmanager/server_p.cpp)
            const QStringList content = QStringList{icon, title, body} + actions;
            if (content == m_lastContent && m_sinceLast.elapsed() < 1000) {
                sendErrorReply(QStringLiteral("org.freedesktop.Notifications.Error.ExcessNotificationGeneration"),
                               QStringLiteral("Created too many similar notifications in quick succession"));
                return 0;
            }
            m_lastContent = content;
            m_sinceLast.start();
        }
        QThread::msleep(msToAnswer);

        const std::scoped_lock lock(m_mutex);
        m_texts << body;
        auto notification = std::ranges::find(m_open, replacesId, &Notification::id);
        if (notification == m_open.end()) {
            m_open.append(Notification());
            notification = m_open.end() - 1;
            notification->id = ++m_lastId;
        }
        *notification = {.id = notification->id, .event = hints.value(QStringLiteral("x-kde-eventId")).toString(), .title = title, .text = body,
                         .icon = icon, .buttons = actions, .urgency = hints.value(QStringLiteral("urgency"), -1).toInt(), .isPersistent = timeout == 0};
        return notification->id;
    }
    void CloseNotification(uint id)
    {
        QThread::msleep(msToClose);
        close(id, 3);
    }
    // NOLINTEND(readability-identifier-naming)

private:
    /// @param reason As in the specification: 2 if the user has closed it, 3 if the program has
    void close(uint id, uint reason)
    {
        {
            const std::scoped_lock lock(m_mutex);
            if (m_open.removeIf([id](const Notification &notification) { return notification.id == id; }) == 0) {
                return;
            }
        }
        emitSignal(QStringLiteral("NotificationClosed"), {id, reason});
    }

    static void emitSignal(const QString &name, const QVariantList &arguments)
    {
        QDBusMessage signal = QDBusMessage::createSignal(PATH, SERVICE, name);
        signal.setArguments(arguments);
        QDBusConnection(SERVICE).send(signal);
    }

    mutable std::mutex m_mutex;
    QList<Notification> m_open;
    QStringList m_texts;
    QStringList m_lastContent;
    QElapsedTimer m_sinceLast;
    uint m_lastId = 0;
};
