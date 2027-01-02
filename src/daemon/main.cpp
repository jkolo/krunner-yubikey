/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_dbus_service.h"

#include <QApplication>
#include <QDBusConnection>
#include <QDBusError>
#include <QDebug>
#include <KLocalizedString>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <thread>

int main(int argc, char *argv[])
{
    // This is how systemd stops the daemon. By default, it would end in the middle of whatever it does. All threads
    // inherit this, so that only the one below gets the signal.
    sigset_t stopSignal{};
    sigemptyset(&stopSignal);
    sigaddset(&stopSignal, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &stopSignal, nullptr);

    const QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("yubikey-oath-daemon"));
    QApplication::setOrganizationName(QStringLiteral("jkolo"));
    QApplication::setOrganizationDomain(QStringLiteral("jkolo.pl"));

    QApplication::setDesktopFileName(QStringLiteral("pl.jkolo.yubikey.oath.daemon"));  // The portal knows us by it
    QApplication::setQuitOnLastWindowClosed(false);
    KLocalizedString::setApplicationDomain("yubikey_oath");

    const YubiKeyOath::Daemon::OathDBusService service;
    QDBusConnection connection = QDBusConnection::sessionBus();
    if (!connection.registerService(QStringLiteral("pl.jkolo.yubikey.oath.daemon"))) {
        qCritical() << "Could not register D-Bus service:"
                    << connection.lastError().message();
        return 1;
    }

    std::thread([stopSignal] {
        int signal = 0;
        sigwait(&stopSignal, &signal);
        QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection);

        // ~OathDBusService() can wait for a key that another application uses, and for the user to open the wallet
        std::this_thread::sleep_for(std::chrono::seconds(3));
        std::_Exit(0);
    }).detach();

    return QApplication::exec();
}
