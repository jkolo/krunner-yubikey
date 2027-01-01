/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDBusConnection>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QTest>

#include <winscard.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include "daemon/services/credential_service.h"
#include "helpers/daemon_test.h"
#include "mocks/virtual_pcsc.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString PASSWORD = QStringLiteral("password");
const QString HOME_ID = QStringLiteral("fedcba0987654321");
const QString HOME_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/devices/dev_") + HOME_ID;
const QString NFC_READER = QStringLiteral("ACS ACR1252 Dual Reader [ACR1252 Dual Reader PICC] 00 00");
const QString SECOND_READER = QStringLiteral("Yubico YubiKey OTP+FIDO+CCID 01 00");

} // namespace

/**
 * @brief Does everything at once that can happen to the daemon, in an order that nobody would think of
 *
 * The other tests know what has to happen. This one only knows that the daemon may neither crash nor use something in the
 * wrong thread, that every caller gets an answer, and that everything works again as soon as it calms down. It is worth
 * most with the sanitizers. LOAD_ROUNDS=100 runs more rounds than usual.
 */
class TestLoad : public DaemonTest
{
    Q_OBJECT

private Q_SLOTS:
    void testCalmsDownAfterEverything_data()
    {
        QTest::addColumn<quint32>("seed");
        const int rounds = qMax(3, qEnvironmentVariableIntValue("LOAD_ROUNDS"));
        for (int seed = 1; seed <= rounds; ++seed) {
            QTest::addRow("%d", seed) << quint32(seed);
        }
    }

    void testCalmsDownAfterEverything()
    {
        QFETCH(const quint32, seed);
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        const auto home = std::make_shared<VirtualYubiKey>(HOME_ID);
        home->addAccount({.name = "GitHub:home"});
        connectKey({{.name = "GitHub:work"}}, PASSWORD);  // plugged in
        bool isWorkPluggedIn = true;
        bool isHomePluggedIn = false;
        bool isHomeOnReader = false;

        QRandomGenerator random(seed);
        QList<QDBusPendingCall> calls;
        QList<QFuture<OathResult<void>>> changes;
        std::vector<std::jthread> otherPrograms;
        const auto anyPath = [&random] { return random.bounded(2) ? DEVICE_PATH : HOME_PATH; };
        const QList<std::function<void()>> events{
            [&] {
                isWorkPluggedIn ? VirtualPcsc::unplug(READER) : VirtualPcsc::plugIn(READER, m_key);
                isWorkPluggedIn = !isWorkPluggedIn;
            },
            [&] {
                isHomePluggedIn ? VirtualPcsc::unplug(SECOND_READER) : VirtualPcsc::plugIn(SECOND_READER, home);
                isHomePluggedIn = !isHomePluggedIn;
            },
            [&] {
                isHomeOnReader ? VirtualPcsc::takeCard(NFC_READER) : VirtualPcsc::placeCard(NFC_READER, home);
                isHomeOnReader = !isHomeOnReader;
            },
            [&] { calls << callRunner("Match", {"git"}); },
            [&] { calls << choose("GitHub:work", "copy"); },
            [&] { calls << choose("GitHub:home", "copy", HOME_ID); },
            [&] { calls << call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {PASSWORD}); },
            [&] { calls << call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"wrong"}); },
            [&] { calls << call(DEVICE_PATH, DEVICE, "ChangePassword", {PASSWORD, PASSWORD}); },
            [&] { calls << call(anyPath(), DEVICE, "Forget", {}); },
            [&] {
                const QVariant name = QVariant::fromValue(QDBusVariant(QStringLiteral("Key %1").arg(random.bounded(100))));
                calls << call(anyPath(), PROPERTIES, "Set", {DEVICE, "Name", name});
            },
            [&] { calls << call(HOME_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "TOTP", "SHA1", 6, 30, 0, false}); },
            [&] { changes << tools().credentials->deleteCredential(HOME_ID, "new"); },
            [&] {
                const auto reset = random.bounded(2) ? VirtualPcsc::Reset::Warm : VirtualPcsc::Reset::PowerCut;
                const QString reader = random.bounded(2) ? READER : NFC_READER;
                otherPrograms.emplace_back([reader, reset] { VirtualPcsc::resetCard(reader, reset); });
            },
            [&] { m_wallet->isLocked() ? m_wallet->unlock() : m_wallet->lock(); },
            [&] { random.bounded(2) ? m_wallet->stayClosed() : m_wallet->openForOthers(); },
            [&] {
                VirtualPcsc::setErrorHook([isOver = std::make_shared<std::atomic<bool>>(false)](const QByteArray &) -> long {
                    return isOver->exchange(true) ? SCARD_S_SUCCESS : SCARD_E_NOT_TRANSACTED;
                });
            },
        };
        for (int i = 0; i < 200; ++i) {
            events.at(random.bounded(events.size()))();
            if (i % 70 == 69) {
                VirtualPcsc::restartService();
            }
            if (i == 100) {
                m_wallet->unlock();  // main() would not wait for the user either
                stopDaemon();
                QCOMPARE(VirtualPcsc::openHandles(), 0);
                calls.clear();
                startDaemon();
            }
            QTest::qWait(random.bounded(20));
        }
        otherPrograms.clear();  // waits for them
        VirtualPcsc::setErrorHook({});
        m_wallet->openForOthers();
        m_wallet->unlock();
        const auto isOver = [](const auto &waited) { return waited.isFinished(); };
        QTRY_VERIFY_WITH_TIMEOUT(std::ranges::all_of(calls, isOver), 20'000);
        QTRY_VERIFY_WITH_TIMEOUT(std::ranges::all_of(changes, isOver), 20'000);
        // Something that was lost is over as well
        QVERIFY(std::ranges::none_of(calls, [](const QDBusPendingCall &call) { return call.error().type() == QDBusError::NoReply; }));
        QVERIFY(std::ranges::all_of(changes, [](const auto &change) { return change.resultCount() == 1; }));

        if (isHomePluggedIn) {
            VirtualPcsc::unplug(SECOND_READER);
        }
        if (isHomeOnReader) {
            VirtualPcsc::takeCard(NFC_READER);
        }
        if (isWorkPluggedIn) {
            VirtualPcsc::unplug(READER);
        }
        QTRY_COMPARE(VirtualPcsc::openHandles(), 0);
        VirtualPcsc::plugIn(READER, m_key);
        VirtualPcsc::placeCard(NFC_READER, home);
        QTRY_COMPARE(state(HOME_PATH), DeviceState::Ready);
        QTRY_COMPARE(state(DEVICE_PATH), DeviceState::Ready);
        const QDBusPendingCall password = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {PASSWORD});  // in case it was forgotten
        QTRY_VERIFY(password.isFinished());
        QVERIFY2(!password.isError(), qPrintable(password.error().message()));

        QTRY_VERIFY(hasAccount("GitHub:work"));
        QTRY_VERIFY(hasAccount("GitHub:home", HOME_ID));
        QVERIFY(calculateCode("GitHub:work"));
        QVERIFY(calculateCode("GitHub:home", HOME_ID));
        QCOMPARE(VirtualPcsc::openHandles(), 2);
    }
};

QTEST_MAIN(TestLoad)
#include "test_load.moc"
