/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QtTest>
#include <QSignalSpy>
#include <memory>

#include "helpers/test_dbus_session.h"
#include "../src/shared/dbus/oath_manager_proxy.h"
#include "../src/shared/types/device_state.h"

using namespace YubiKeyOath::Shared;

/**
 * @brief Starts the installed daemon in a D-Bus session of its own
 *
 * What the daemon does with a key is tested by test_oath_device_manager and test_oath_dbus_service.
 *
 * NOTE: This test runs with dbus-run-session wrapper (see CMakeLists.txt)
 * to ensure isolated D-Bus session and avoid conflicts with production daemon.
 */
class TestE2EDeviceLifecycle : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();

    // Test cases
    void testDeviceStateTransitions();

private:
    // Test infrastructure
    TestDbusSession m_testBus;  // Own D-Bus session for isolation
    OathManagerProxy* m_manager = nullptr;
};

void TestE2EDeviceLifecycle::initTestCase()
{
    // The installed daemon uses the PC/SC service, KWallet and database of whoever runs the test
    if (!qEnvironmentVariableIsSet("YUBIKEY_OATH_SANDBOX")) {
        QSKIP("starts /usr/bin/yubikey-oath-daemon; set YUBIKEY_OATH_SANDBOX=1 only where it cannot reach a real key");
    }

    qDebug() << "\n========================================";
    qDebug() << "E2E Test: Device Lifecycle";
    qDebug() << "========================================\n";

    // Start isolated D-Bus session
    QVERIFY2(m_testBus.start(), "Failed to start isolated D-Bus session");
    qDebug() << "Test D-Bus session started at:" << m_testBus.address();

    // Set session bus address for this process (so OathManagerProxy::instance() uses test bus)
    qputenv("DBUS_SESSION_BUS_ADDRESS", m_testBus.address().toUtf8());

    // Start daemon on test bus
    QVERIFY2(m_testBus.startDaemon(QStringLiteral("/usr/bin/yubikey-oath-daemon"), {}, 1000),
             "Failed to start daemon on test bus");
    qDebug() << "Daemon started on test bus";

    // Create manager proxy (uses sessionBus which now points to test bus)
    m_manager = OathManagerProxy::instance();
    QVERIFY2(m_manager != nullptr, "Failed to create OathManagerProxy");

    // Wait for daemon to be available
    QTest::qWait(500);

    qDebug() << "E2E Test initialized with isolated D-Bus session\n";
}

void TestE2EDeviceLifecycle::cleanupTestCase()
{
    qDebug() << "\nE2E Test cleanup starting...";

    // Stop test bus (automatically stops daemon first, then D-Bus session)
    // This ensures proper cleanup order: daemon → D-Bus session
    m_testBus.stop();

    // m_manager is a singleton, don't delete it
    // (it will be cleaned up when QCoreApplication exits)

    qDebug() << "E2E Test cleanup complete";
}

void TestE2EDeviceLifecycle::testDeviceStateTransitions()
{
    qDebug() << "\n--- Test: Device State Transitions ---";

    // Test device state enum values
    QCOMPARE(static_cast<int>(DeviceState::Disconnected), 0x00);
    QCOMPARE(static_cast<int>(DeviceState::Connecting), 0x01);
    QCOMPARE(static_cast<int>(DeviceState::Authenticating), 0x02);
    QCOMPARE(static_cast<int>(DeviceState::FetchingCredentials), 0x03);
    QCOMPARE(static_cast<int>(DeviceState::Ready), 0x04);
    QCOMPARE(static_cast<int>(DeviceState::Error), 0xFF);

    // Test state helper functions
    QVERIFY(isDeviceStateTransitional(DeviceState::Connecting));
    QVERIFY(isDeviceStateTransitional(DeviceState::Authenticating));
    QVERIFY(isDeviceStateTransitional(DeviceState::FetchingCredentials));
    QVERIFY(!isDeviceStateTransitional(DeviceState::Ready));
    QVERIFY(!isDeviceStateTransitional(DeviceState::Disconnected));

    QVERIFY(isDeviceStateReady(DeviceState::Ready));
    QVERIFY(!isDeviceStateReady(DeviceState::Connecting));

    qDebug() << "✓ Device state transitions test passed";
}

QTEST_MAIN(TestE2EDeviceLifecycle)
#include "test_e2e_device_lifecycle.moc"
