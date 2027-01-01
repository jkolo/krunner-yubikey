/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QTest>

#include <memory>

#include "fakes/fake_notifications.h"
#include "fakes/fake_wallet.h"
#include "helpers/daemon_process.h"
#include "helpers/private_session.h"

using namespace YubiKeyOath::Shared;

namespace {

/// After this time, main() ends the process, whatever still runs
constexpr int MAX_MS_TO_STOP = 3000;

/// After this time, systemd kills the process (TimeoutStopSec)
constexpr int MS_UNTIL_KILLED = 5000;

} // namespace

/**
 * @brief Tests how the daemon starts and stops
 *
 * This needs the finished program. What the daemon does in between is tested without another process, by tests that
 * derive from DaemonTest.
 */
class TestDaemonProcess : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_session.start());
        m_wallet = m_session.offer<FakeWallet>();
        QVERIFY(m_wallet);
        m_notifications = m_session.offer<FakeNotifications>();
        QVERIFY(m_notifications);
    }

    void init()
    {
        m_wallet->clear();
        m_notifications->clear();
        m_daemon = std::make_unique<DaemonProcess>();
        QVERIFY(m_daemon->start());
    }

    void cleanup()
    {
        m_daemon.reset();
        QTRY_VERIFY(!QDBusConnection::sessionBus().interface()->isServiceRegistered(DaemonProcess::SERVICE));
    }

    void testUnlocksKeyWithPasswordFromWallet()
    {
        m_wallet->setPassword("yubikey_1234567890abcdef", "a password only for this test");

        m_daemon->send("plug in a password only for this test");

        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Ready);
        QVERIFY(DaemonProcess::hasValidPassword());
    }

    void testSecondDaemonGivesUp()
    {
        DaemonProcess second;

        QVERIFY(second.start());

        QCOMPARE(second.exitCode(), 1);
    }

    void testStops_data()
    {
        QTest::addColumn<bool>("connected");
        QTest::addColumn<bool>("dialogOpen");
        QTest::newRow("without a key") << false << false;
        QTest::newRow("with a key") << true << false;
        QTest::newRow("with an open dialog") << true << true;
    }

    void testStops()
    {
        QFETCH(const bool, connected);
        QFETCH(const bool, dialogOpen);
        if (connected) {
            connectKey();
        }
        if (dialogOpen) {
            const QDBusPendingCall reply = DaemonProcess::addCredential(QString());
            QTRY_VERIFY(reply.isFinished());
            QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
        }

        m_daemon->requestStop();

        QCOMPARE(m_daemon->exitCode(), 0);
        QVERIFY(m_daemon->msToStop() < MAX_MS_TO_STOP);
    }

    void testFinishesRequestBeforeItStops()
    {
        connectKey();
        QVERIFY(m_daemon->useKey());
        const QDBusPendingCall reply = DaemonProcess::addCredential("new");
        QVERIFY(m_daemon->waitsForKey());

        m_daemon->requestStop();
        QTest::qWait(500);
        m_daemon->send("release");

        QCOMPARE(m_daemon->exitCode(), 0);
        QVERIFY(m_daemon->msToStop() < MAX_MS_TO_STOP);
        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
    }

    void testStopsAlthoughOtherApplicationKeepsKey()
    {
        connectKey();
        QVERIFY(m_daemon->useKey());
        DaemonProcess::addCredential("new");
        QVERIFY(m_daemon->waitsForKey());

        m_daemon->requestStop();

        QCOMPARE(m_daemon->exitCode(), 0);
        QVERIFY(m_daemon->msToStop() < MS_UNTIL_KILLED);
    }

    void testStopsAlthoughWalletIsLocked()
    {
        connectKey();
        const int timesOpened = m_wallet->timesOpened;
        m_wallet->lock();
        DaemonProcess::call(DaemonProcess::DEVICE, "Forget", {});
        QTRY_VERIFY(m_wallet->timesOpened > timesOpened);

        m_daemon->requestStop();

        QCOMPARE(m_daemon->exitCode(), 0);
        QVERIFY(m_daemon->msToStop() < MS_UNTIL_KILLED);
    }

    void testLeavesNoNotification_data()
    {
        QTest::addColumn<bool>("isKeyInUse");
        QTest::newRow("has nothing to do") << false;
        QTest::newRow("waits for the key until it is killed") << true;
    }

    void testLeavesNoNotification()
    {
        QFETCH(const bool, isKeyInUse);
        connectKey();
        DaemonProcess::copyCode();
        QTRY_COMPARE(m_notifications->open().size(), 1);
        if (isKeyInUse) {
            QVERIFY(m_daemon->useKey());
            DaemonProcess::copyCode();
            QVERIFY(m_daemon->waitsForKey());
        }
        FakeNotifications::tellNumbers();
        QCOMPARE(DaemonProcess::state(), DeviceState::Ready);

        m_daemon->requestStop();

        QCOMPARE(m_daemon->exitCode(), 0);
        QTRY_COMPARE(m_notifications->open().size(), 0);
    }

private:
    void connectKey()
    {
        m_daemon->send("plug in");
        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Ready);
    }

    PrivateSession m_session;
    FakeWallet *m_wallet = nullptr;
    FakeNotifications *m_notifications = nullptr;
    std::unique_ptr<DaemonProcess> m_daemon;
};

QTEST_GUILESS_MAIN(TestDaemonProcess)
#include "test_daemon_process.moc"
