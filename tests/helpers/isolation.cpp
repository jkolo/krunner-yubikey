/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

namespace {

/**
 * Every test program contains this object. Before main(), it separates the program from the session of whoever has
 * started it: there is no message bus, no pcscd, no keyboard and no screen, and all directories are its own.
 * PrivateSession adds a message bus.
 */
struct Isolation {
    Isolation()
    {
        if (!directory.isValid()) {
            qFatal("Tests need a temporary directory");
        }
        for (const char *variable : {"HOME", "XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_RUNTIME_DIR", "XDG_STATE_HOME"}) {
            const QString path = directory.filePath(QString::fromLatin1(variable));
            QDir().mkpath(path);
            QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            qputenv(variable, QFile::encodeName(path));
        }
        for (const char *variable : {"DISPLAY", "LIBPCSCLITE_DELEGATE", "WAYLAND_DISPLAY", "XDG_CONFIG_DIRS"}) {
            qunsetenv(variable);
        }
        qputenv("XDG_DATA_DIRS", TEST_DATA ":/usr/local/share:/usr/share");  // with the files that belong to this source code
        qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent");
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/nonexistent");
        qputenv("PCSCLITE_CSOCK_NAME", "/nonexistent");
        qputenv("YUBIKEY_OATH_INPUT_DEVICES", "/nonexistent");
        qputenv("QT_QPA_PLATFORM", "offscreen");
        qputenv("QT_FORCE_STDERR_LOGGING", "1");  // otherwise the daemon may write to the journal
        // The tests compare the texts of the program
        qputenv("LANGUAGE", "en");
        qputenv("LC_ALL", "C.UTF-8");
    }

    QTemporaryDir directory;
} isolation;

} // namespace
