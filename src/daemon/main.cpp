/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "oath_dbus_service.h"

#include <QApplication>
#include <QDBusConnection>
#include <QDBusError>
#include <QDebug>
#include <KLocalizedString>
#include <KSignalHandler>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <thread>

int main(int argc, char *argv[])
{
    // NOLINTNEXTLINE(misc-const-correctness) - QApplication is modified internally by Qt
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("yubikey-oath-daemon"));
    app.setOrganizationName(QStringLiteral("jkolo"));
    app.setOrganizationDomain(QStringLiteral("jkolo.pl"));

    // Daemon should continue running even when dialogs are closed
    app.setQuitOnLastWindowClosed(false);

    // Set translation domain for i18n
    KLocalizedString::setApplicationDomain("yubikey_oath");

    // Set desktop file name for XDG Portal app ID
    app.setDesktopFileName(QStringLiteral("pl.jkolo.yubikey.oath.daemon"));

    // Create service
    const YubiKeyOath::Daemon::OathDBusService service;

    // Register on session bus
    QDBusConnection connection = QDBusConnection::sessionBus();

    if (!connection.registerService(QStringLiteral("pl.jkolo.yubikey.oath.daemon"))) {
        qCritical() << "Could not register D-Bus service:"
                    << connection.lastError().message();
        return 1;
    }

    // This is how systemd stops the daemon. By default, it would end in the middle of whatever it does.
    KSignalHandler::self()->watchSignal(SIGTERM);
    QObject::connect(KSignalHandler::self(), &KSignalHandler::signalReceived, &app, &QCoreApplication::quit);

    const int exitCode = app.exec();

    // ~OathDBusService() waits for the requests that still use it, but another application can hold a
    // device for any length of time
    std::thread([exitCode] {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        std::_Exit(exitCode);
    }).detach();
    return exitCode;
}
