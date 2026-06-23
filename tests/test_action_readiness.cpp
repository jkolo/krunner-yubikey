/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Unit tests for shouldDeferActionUntilReady() — the policy that decides whether
 * a credential action (copy/type) must wait for the device to become Ready
 * (arming the reconnect workflow) or may run immediately.
 *
 * Regression context: activating a credential on a disconnected or still
 * initializing device used to fail silently with no reconnect notification.
 * The fix defers the action in exactly the states pinned down here.
 */

#include <QtTest>

#include "daemon/actions/action_readiness.h"
#include "shared/types/device_state.h"

using namespace YubiKeyOath;
using YubiKeyOath::Shared::DeviceState;
using YubiKeyOath::Daemon::shouldDeferActionUntilReady;

class TestActionReadiness : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void readyDeviceRunsImmediately();
    void offlineDeviceIsDeferred();
    void transitionalStatesAreDeferred();
    void errorStateIsNotDeferred();
};

void TestActionReadiness::readyDeviceRunsImmediately()
{
    // A fully initialized device must execute the action now — never defer.
    QVERIFY(!shouldDeferActionUntilReady(DeviceState::Ready));
}

void TestActionReadiness::offlineDeviceIsDeferred()
{
    // Symptom 1: device unplugged (callers map a missing device to Disconnected).
    // The action must wait for reconnect instead of failing silently.
    QVERIFY(shouldDeferActionUntilReady(DeviceState::Disconnected));
}

void TestActionReadiness::transitionalStatesAreDeferred()
{
    // Symptom 2: device just re-plugged and still initializing (credential cache
    // empty). The action must wait for Ready, not race ahead and fail.
    QVERIFY(shouldDeferActionUntilReady(DeviceState::Connecting));
    QVERIFY(shouldDeferActionUntilReady(DeviceState::Authenticating));
    QVERIFY(shouldDeferActionUntilReady(DeviceState::FetchingCredentials));
}

void TestActionReadiness::errorStateIsNotDeferred()
{
    // In Error (e.g. wrong password) waiting for deviceConnectedAndAuthenticated
    // would never fire — so do NOT defer; let the real error surface.
    QVERIFY(!shouldDeferActionUntilReady(DeviceState::Error));
}

QTEST_MAIN(TestActionReadiness)
#include "test_action_readiness.moc"
