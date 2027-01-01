/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QThread>

#include <atomic>

#include "types/managed_objects.h"

/// What version 2.6.0 tells of itself
class OldManager : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "pl.jkolo.yubikey.oath.Manager")
    Q_PROPERTY(QString Version READ version)

public:
    explicit OldManager(QObject *parent) : QDBusAbstractAdaptor(parent) {}

    [[nodiscard]] QString version() const { return QStringLiteral("2.6.0"); }
};

/**
 * A daemon that does not tell the version of its interface, which the settings window talks to after an update. It has one key.
 */
class OldDaemon : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.DBus.ObjectManager")

public:
    static inline const QString SERVICE = QStringLiteral("pl.jkolo.yubikey.oath.daemon");
    static inline const QString PATH = QStringLiteral("/pl/jkolo/yubikey/oath");

    static inline const QString KEY_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/devices/42");

    OldDaemon() { new OldManager(this); }

    bool changesNameAtOnce = false;  ///< twice, right after the answer
    std::atomic<bool> isBusy = false;  ///< Answers later

    /// Ends the one from PrivateSession::offer()
    static void stop()
    {
        QDBusConnection connection(SERVICE);
        connection.unregisterService(SERVICE);
        connection.unregisterObject(PATH);
    }

public Q_SLOTS:
    ManagedObjectMap GetManagedObjects()
    {
        while (isBusy && !QThread::currentThread()->isInterruptionRequested()) {
            QThread::msleep(10);
        }
        const ManagedObjectMap objects{
            // Like version 2.6.0, which also had an object for every account
            {QDBusObjectPath(KEY_PATH), {{"pl.jkolo.yubikey.oath.Device", {{"Name", "Work"}, {"RequiresPassword", false}}},
                                         {"pl.jkolo.yubikey.oath.DeviceSession", {{"State", QVariant::fromValue(uchar{4})}}}}},
            {QDBusObjectPath(KEY_PATH + "/credentials/a"), {{"pl.jkolo.yubikey.oath.Credential", {{"Name", "GitHub"}}}}},
        };
        if (!changesNameAtOnce) {
            return objects;
        }
        setDelayedReply(true);
        connection().send(message().createReply(QVariant::fromValue(objects)));
        for (const char *const name : {"Home", "Office"}) {
            QDBusMessage change = QDBusMessage::createSignal(KEY_PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged");
            change.setArguments({"pl.jkolo.yubikey.oath.Device", QVariantMap{{"Name", name}}, QStringList()});
            connection().send(change);
        }
        return {};
    }
};
