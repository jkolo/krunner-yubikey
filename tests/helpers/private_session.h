/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QDBusConnection>
#include <QFile>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTemporaryDir>
#include <QThread>


#include "child_process.h"

/**
 * @brief A message bus for the test alone
 *
 * Unlike the usual session bus, it does not start other services such as KWallet.
 */
class PrivateSession
{
public:
    PrivateSession() = default;
    ~PrivateSession()
    {
        m_serviceThread.requestInterruption();  // for a service that keeps the daemon waiting
        m_serviceThread.quit();
        m_serviceThread.wait();
        m_bus.kill();
        m_bus.waitForFinished();
    }
    Q_DISABLE_COPY_MOVE(PrivateSession)

    /// Call it before anything uses the session bus
    [[nodiscard]] bool start()
    {
        QFile config(m_directory.filePath(QStringLiteral("bus.conf")));
        if (!m_directory.isValid() || !config.open(QIODevice::WriteOnly)) {
            return false;
        }
        config.write("<busconfig><type>session</type><listen>unix:path=" + QFile::encodeName(m_directory.filePath(QStringLiteral("bus")))
                     + "</listen><policy context=\"default\"><allow send_destination=\"*\"/><allow receive_sender=\"*\"/>"
                       "<allow own=\"*\"/></policy></busconfig>");
        config.close();
        endWithParent(m_bus);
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

    /**
     * @brief Offers another service on the bus
     *
     * Its slots are called in a thread of their own, because the daemon may block the thread of the test until it has
     * the answer.
     *
     * @return The service, or nullptr if that did not work
     */
    template<class Service>
    [[nodiscard]] Service *offer()
    {
        auto *const service = new Service;
        service->moveToThread(&m_serviceThread);
        QObject::connect(&m_serviceThread, &QThread::finished, service, &QObject::deleteLater);  // QtDBus wants it to end in its thread
        m_serviceThread.start();
        QDBusConnection bus = QDBusConnection::connectToBus(m_busAddress, Service::SERVICE);
        return bus.registerObject(Service::PATH, service, QDBusConnection::ExportAllSlots | QDBusConnection::ExportAdaptors) && bus.registerService(Service::SERVICE)
            ? service
            : nullptr;
    }

private:
    QThread m_serviceThread;
    QTemporaryDir m_directory;
    QProcess m_bus;
    QString m_busAddress;
};
