/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QDBusPendingCall>
#include <QElapsedTimer>
#include <QProcess>
#include <QString>
#include <QTemporaryDir>
#include <QVariantList>

#include "shared/types/device_state.h"

/**
 * @brief The daemon as it gets installed, in a process of its own
 *
 * Only pcscd is replaced, by the module fake_pcsc, unless LIBPCSCLITE_DELEGATE names another one. Everything else that the
 * daemon needs is on the message bus, see PrivateSession.
 */
class DaemonProcess
{
public:
    static inline const QString SERVICE = QStringLiteral("pl.jkolo.yubikey.oath.daemon");
    static inline const QString DEVICE = QStringLiteral("pl.jkolo.yubikey.oath.Device");
    static inline const QString DEVICE_SESSION = QStringLiteral("pl.jkolo.yubikey.oath.DeviceSession");

    DaemonProcess() = default;
    ~DaemonProcess();
    Q_DISABLE_COPY_MOVE(DaemonProcess)

    /// Call it after PrivateSession::start(). @return Whether other programs can reach the daemon now
    [[nodiscard]] bool start();
    /// Asks the daemon to stop, like systemd
    void requestStop();
    /// @return The exit code of the daemon, or -1 if it did not end by itself
    int exitCode();
    /// @return How long the daemon needed to stop
    [[nodiscard]] qint64 msToStop() const { return m_msToStop; }

    /// Changes something for the key, see fake_pcsc.cpp
    void send(const QByteArray &command);
    /// The key is in use by another application until send("release")
    [[nodiscard]] bool useKey() { return sendAndWait("use"); }
    /// Another application uses the key. Waits until the daemon wants to use it, too.
    [[nodiscard]] bool waitsForKey() { return sendAndWait("wait"); }

    /// Asks the daemon to do something with that key, like another program
    static QDBusPendingCall call(const QString &interface, const QString &method, const QVariantList &arguments);
    /// Without a name, the daemon opens the dialog
    static QDBusPendingCall addCredential(const QString &name);
    /// Asks for the code of the account "GitHub:user"
    static QDBusPendingCall copyCode();
    [[nodiscard]] static YubiKeyOath::Shared::DeviceState state();
    [[nodiscard]] static bool hasValidPassword();

private:
    /// @return Whether the module has answered
    [[nodiscard]] bool sendAndWait(const QByteArray &command);

    QTemporaryDir m_data;
    QProcess m_process;
    QElapsedTimer m_stopRequested;
    qint64 m_msToStop = 0;
};
