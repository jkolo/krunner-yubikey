/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "daemon_process.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#include <QProcessEnvironment>
#include <QTest>

#include "child_process.h"

using namespace YubiKeyOath::Shared;

namespace {

const QString KEY_ID = QStringLiteral("1234567890abcdef");
const QString KEY_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/devices/dev_") + KEY_ID;

/// @return A property of the interface DeviceSession, invalid if the daemon does not know the key
QVariant property(const QString &name)
{
    const QDBusReply<QDBusVariant> reply = DaemonProcess::call(QStringLiteral("org.freedesktop.DBus.Properties"),
                                                               QStringLiteral("Get"), {DaemonProcess::DEVICE_SESSION, name});
    return reply.isValid() ? reply.value().variant() : QVariant();
}

} // namespace

DaemonProcess::~DaemonProcess()
{
    m_process.kill();
    m_process.waitForFinished();
}

bool DaemonProcess::start()
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    if (const QString module = QStringLiteral("LIBPCSCLITE_DELEGATE"); !environment.contains(module)) {
        environment.insert(module, QStringLiteral(FAKE_PCSC));
    }
    environment.insert(QStringLiteral("XDG_DATA_HOME"), m_data.path());
    m_process.setProcessEnvironment(environment);
    m_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    endWithParent(m_process);
    m_process.start(QStringLiteral(DAEMON), {});
    return m_process.waitForStarted()
        && QTest::qWaitFor([] { return QDBusConnection::sessionBus().interface()->isServiceRegistered(SERVICE); }, 15'000);
}

void DaemonProcess::requestStop()
{
    m_stopRequested.start();
    m_process.terminate();
}

int DaemonProcess::exitCode()
{
    const bool ended = QTest::qWaitFor([this] { return m_process.state() == QProcess::NotRunning; }, 10'000);
    m_msToStop = m_stopRequested.isValid() ? m_stopRequested.elapsed() : 0;
    return ended && m_process.exitStatus() == QProcess::NormalExit ? m_process.exitCode() : -1;
}

void DaemonProcess::send(const QByteArray &command)
{
    m_process.write(command + '\n');
    m_process.waitForBytesWritten();
}

bool DaemonProcess::sendAndWait(const QByteArray &command)
{
    send(command);
    return QTest::qWaitFor([this] { return m_process.canReadLine(); }) && !m_process.readLine().isEmpty();
}

QDBusPendingCall DaemonProcess::call(const QString &interface, const QString &method, const QVariantList &arguments)
{
    QDBusMessage message = QDBusMessage::createMethodCall(SERVICE, KEY_PATH, interface, method);
    message.setArguments(arguments);
    return QDBusConnection::sessionBus().asyncCall(message);
}

QDBusPendingCall DaemonProcess::addCredential(const QString &name)
{
    return call(DEVICE, QStringLiteral("AddCredential"),
                {name, QStringLiteral("JBSWY3DPEHPK3PXP"), QString(), QString(), 0, 0, 0, false});
}

QDBusPendingCall DaemonProcess::copyCode()
{
    QDBusMessage message = QDBusMessage::createMethodCall(SERVICE, QStringLiteral("/pl/jkolo/yubikey/oath/runner"),
                                                          QStringLiteral("org.kde.krunner1"), QStringLiteral("Run"));
    message.setArguments({QStringLiteral("yubikey_%1_GitHub:user").arg(KEY_ID), QStringLiteral("copy")});
    return QDBusConnection::sessionBus().asyncCall(message);
}

DeviceState DaemonProcess::state()
{
    const QVariant state = property(QStringLiteral("State"));
    return state.isValid() ? static_cast<DeviceState>(state.toUInt()) : DeviceState::Disconnected;
}

bool DaemonProcess::hasValidPassword()
{
    return property(QStringLiteral("HasValidPassword")).toBool();
}
