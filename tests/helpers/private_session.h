/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QFile>
#include <QProcess>
#include <QString>
#include <QTemporaryDir>

/**
 * @brief Keeps a test away from the files, the message bus and the running daemon of whoever starts it
 *
 * Unlike the usual session bus, this one does not start other services such as KWallet.
 */
class PrivateSession
{
public:
    PrivateSession() = default;
    ~PrivateSession()
    {
        m_bus.kill();
        m_bus.waitForFinished();
    }
    Q_DISABLE_COPY_MOVE(PrivateSession)

    /// Call it before anything uses the session bus or a file of the user
    [[nodiscard]] bool start()
    {
        QFile config(m_directory.filePath(QStringLiteral("bus.conf")));
        if (!m_directory.isValid() || !config.open(QIODevice::WriteOnly)) {
            return false;
        }
        for (const char *variable : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME"}) {
            qputenv(variable, m_directory.path().toLocal8Bit());
        }
        config.write("<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><policy context=\"default\">"
                     "<allow send_destination=\"*\"/><allow receive_sender=\"*\"/><allow own=\"*\"/></policy></busconfig>");
        config.close();
        m_bus.start(QStringLiteral("dbus-daemon"), {QStringLiteral("--nofork"), QStringLiteral("--print-address"),
                                                    QStringLiteral("--config-file=") + config.fileName()});
        if (!m_bus.waitForReadyRead()) {
            return false;
        }
        const QByteArray address = m_bus.readLine().trimmed();
        m_busAddress = QString::fromLatin1(address);
        return qputenv("DBUS_SESSION_BUS_ADDRESS", address);
    }

    [[nodiscard]] const QString &busAddress() const { return m_busAddress; }

private:
    QTemporaryDir m_directory;
    QProcess m_bus;
    QString m_busAddress;
};
