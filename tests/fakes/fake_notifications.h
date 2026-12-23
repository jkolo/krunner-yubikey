/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDBusConnection>
#include <QDBusContext>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

/// Stands in for the desktop, because the daemon does not even try to show a notification if nobody could
class FakeNotifications : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")

public:
    explicit FakeNotifications(const QDBusConnection &bus)
        : m_bus(bus)
    {
        m_registered = m_bus.registerObject(QStringLiteral("/org/freedesktop/Notifications"), this, QDBusConnection::ExportAllSlots)
            && m_bus.registerService(SERVICE);
    }
    ~FakeNotifications() override { m_bus.unregisterService(SERVICE); }
    Q_DISABLE_COPY_MOVE(FakeNotifications)

    [[nodiscard]] bool isRegistered() const { return m_registered; }
    [[nodiscard]] const QStringList &texts() const { return m_texts; }
    void clear()
    {
        m_texts.clear();
        m_lastContent.clear();
    }

public Q_SLOTS:
    // NOLINTBEGIN(readability-identifier-naming) - the names are those of the specification
    uint Notify(const QString &, uint replacesId, const QString &icon, const QString &title, const QString &body,
                const QStringList &actions, const QVariantMap &, int)
    {
        // Plasma does the same (libnotificationmanager/server_p.cpp)
        const QStringList content = QStringList{icon, title, body} + actions;
        if (content == m_lastContent && m_sinceLast.elapsed() < 1000) {
            sendErrorReply(QStringLiteral("org.freedesktop.Notifications.Error.ExcessNotificationGeneration"),
                           QStringLiteral("Created too many similar notifications in quick succession"));
            return 0;
        }
        m_lastContent = content;
        m_sinceLast.start();

        m_texts.append(body);
        return replacesId != 0 ? replacesId : ++m_lastId;
    }
    void CloseNotification(uint) {}
    // NOLINTEND(readability-identifier-naming)

private:
    static inline const QString SERVICE = QStringLiteral("org.freedesktop.Notifications");

    QDBusConnection m_bus;
    QStringList m_texts;
    QStringList m_lastContent;
    QElapsedTimer m_sinceLast;
    uint m_lastId = 0;
    bool m_registered = false;
};
