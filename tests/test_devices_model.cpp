/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QAbstractItemModelTester>
#include <QDBusConnection>
#include <QDBusMetaType>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTest>

#include <memory>

#include "config/devices_model.h"
#include "fakes/old_daemon.h"
#include "helpers/daemon_test.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"

using namespace YubiKeyOath::Shared;
using YubiKeyOath::Config::DevicesModel;

namespace {

const QString PASSWORD = QStringLiteral("password");

} // namespace

/// The list of keys in the settings window, with the real daemon
class TestDevicesModel : public DaemonTest
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        DaemonTest::init();
        QVERIFY(QDBusConnection::sessionBus().registerService(OldDaemon::SERVICE));  // which is what main() does
    }

    void cleanup()
    {
        QDBusConnection::sessionBus().unregisterService(OldDaemon::SERVICE);
        DaemonTest::cleanup();
    }

    void testListsKeys()
    {
        connectKey();
        const auto model = open();
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(value("path"), DEVICE_PATH);
        QCOMPARE(value("name"), "YubiKey 5 NFC");
        QCOMPARE(value("iconName"), "yubikey-5-nfc");
        QCOMPARE(value("status"), "Connected");
        QCOMPARE(value("isConnected"), true);
        QCOMPARE(value("canChangePassword"), true);
        QCOMPARE(value("isBusy"), false);
        QCOMPARE(value("problem"), QString());
        QVERIFY(!model->isOutdated());

        VirtualPcsc::plugIn(NITROKEY_READER, std::make_shared<VirtualNitrokey>(KEY_ID));

        QTRY_COMPARE(model->rowCount(), 2);
        QCOMPARE(value("name", NITROKEY_PATH), "Nitrokey 3 - 562721119");
        QTRY_COMPARE(value("status", NITROKEY_PATH), "Connected");
        QCOMPARE(value("canChangePassword", NITROKEY_PATH), false);
        QCOMPARE(value("status"), "Connected");
    }

    void testFollowsKey()
    {
        const auto model = open();
        QCOMPARE(model->rowCount(), 0);

        connectKey();
        QTRY_COMPARE(value("status"), "Connected");

        unplugKey();
        QTRY_COMPARE(value("status"), "Last seen: Just now");
        QCOMPARE(value("isConnected"), false);
        QCOMPARE(value("canChangePassword"), false);

        HeldAnswers answers(QByteArray::fromHex("00a40001"));  // of CALCULATE ALL
        plugInKey();
        QTRY_COMPARE(value("status"), "Connecting…");
        QCOMPARE(value("canChangePassword"), false);
        HeldAnswers::stop();
        answers.release();
        QTRY_COMPARE(value("status"), "Connected");
    }

    void testTellsWhetherPasswordIsKnown_data()
    {
        QTest::addColumn<QString>("inWallet");
        QTest::addColumn<QString>("status");
        QTest::addColumn<bool>("needsPassword");
        QTest::newRow("known") << PASSWORD << "Authorized" << false;
        QTest::newRow("unknown") << QString() << "Password required" << true;
        QTest::newRow("wrong") << "other" << "Password required" << true;
    }

    void testTellsWhetherPasswordIsKnown()
    {
        QFETCH(const QString, inWallet);
        QFETCH(const QString, status);
        const auto model = open();

        connectProtectedKey(inWallet);

        QTRY_COMPARE(value("hasPassword"), true);
        QTRY_COMPARE(value("status"), status);
        QTEST(value("needsPassword").toBool(), "needsPassword");

        unplugKey();
        QTRY_COMPARE(value("isConnected"), false);
        QCOMPARE(value("needsPassword"), false);
    }

    void testChangesName()
    {
        connectKey();
        const auto model = open();

        model->setName(DEVICE_PATH, " Work ");

        QCOMPARE(value("isBusy"), true);
        QTRY_COMPARE(value("isBusy"), false);
        QCOMPARE(value("name"), "Work");
        QCOMPARE(value("problem"), QString());
        QCOMPARE(property(DEVICE, "Name"), "Work");

        model->setName(DEVICE_PATH, "Work");  // the daemon has nothing to do
        QTRY_COMPARE(value("isBusy"), false);
        QCOMPARE(value("problem"), QString());
    }

    void testTellsThatNameWasNotChanged()
    {
        restartWithoutDatabase();
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        plugInKey();
        const auto model = open();
        QTRY_COMPARE(value("status"), "Connected");
        const QVariant name = value("name");

        model->setName(DEVICE_PATH, "Work");

        QTRY_COMPARE(value("problem"), "The name could not be changed");
        QCOMPARE(value("name"), name);
        QCOMPARE(value("isWarning"), false);

        model->dismissProblem(DEVICE_PATH);
        QCOMPARE(value("problem"), QString());
    }

    void testForgetsKey()
    {
        connectKey({}, PASSWORD);
        unplugKey();
        const auto model = open();
        QCOMPARE(model->rowCount(), 1);

        model->forget(DEVICE_PATH);

        QTRY_COMPARE(model->rowCount(), 0);
        QCOMPARE(m_wallet->password("yubikey_" + KEY_ID), QString());
    }

    void testEntersPassword_data()
    {
        QTest::addColumn<QString>("entered");
        QTest::addColumn<bool>("walletRefuses");
        QTest::addColumn<QString>("status");
        QTest::addColumn<QString>("problem");
        QTest::addColumn<bool>("isWarning");
        QTest::newRow("right") << PASSWORD << false << "Authorized" << QString() << false;
        QTest::newRow("wrong") << "other" << false << "Password required" << "Wrong password" << false;
        QTest::newRow("right, but not saved") << PASSWORD << true << "Authorized"
                                              << "The device has accepted the password, but it could not be saved in KWallet" << true;
    }

    void testEntersPassword()
    {
        QFETCH(const QString, entered);
        QFETCH(const bool, walletRefuses);
        QFETCH(const QString, status);
        QFETCH(const QString, problem);
        const int handle = m_wallet->validHandle;
        const auto openWallet = qScopeGuard([this, handle] { m_wallet->validHandle = handle; });
        if (walletRefuses) {
            m_wallet->validHandle = -1;
        }
        const auto model = open();
        connectProtectedKey();
        QTRY_COMPARE(value("needsPassword"), true);
        bool wasBusy = true;
        connect(model.get(), &DevicesModel::finished, this, [this, &wasBusy] { wasBusy = value("isBusy").toBool(); });
        const QSignalSpy finished(model.get(), &DevicesModel::finished);

        model->enterPassword(DEVICE_PATH, entered);

        QTRY_COMPARE(finished, (QList<QList<QVariant>>{{DEVICE_PATH, problem.isEmpty() || walletRefuses}}));
        QVERIFY(!wasBusy);
        QCOMPARE(value("isBusy"), false);
        QCOMPARE(value("problem"), problem);
        QTEST(value("isWarning").toBool(), "isWarning");
        QTRY_COMPARE(value("status"), status);
    }

    void testChangesPassword_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("entered");
        QTest::addColumn<QString>("after");
        QTest::addColumn<QString>("problem");
        QTest::newRow("set") << QString() << QString() << "new" << QString();
        QTest::newRow("changed") << PASSWORD << PASSWORD << "new" << QString();
        QTest::newRow("removed") << PASSWORD << PASSWORD << QString() << QString();
        QTest::newRow("wrong") << PASSWORD << "other" << "new" << "Wrong password";
    }

    void testChangesPassword()
    {
        QFETCH(const QString, before);
        QFETCH(const QString, entered);
        QFETCH(const QString, after);
        QFETCH(const QString, problem);
        connectKey({}, before);
        const auto model = open();
        QCOMPARE(value("hasPassword"), !before.isEmpty());

        model->changePassword(DEVICE_PATH, entered, after);

        QTRY_COMPARE(value("isBusy"), false);
        QCOMPARE(value("problem"), problem);
        const QString password = problem.isEmpty() ? after : before;
        QVERIFY(m_key->hasPassword(password));
        QTRY_COMPARE(value("hasPassword"), !password.isEmpty());
    }

    /// A key can be in use for any length of time
    void testDoesOneThingAfterTheOther()
    {
        connectKey({}, PASSWORD);
        VirtualPcsc::plugIn(NITROKEY_READER, std::make_shared<VirtualNitrokey>(KEY_ID));
        const auto model = open();
        QTRY_COMPARE(value("status", NITROKEY_PATH), "Connected");
        HeldAnswers answers;

        model->changePassword(DEVICE_PATH, PASSWORD, "first");
        QTRY_VERIFY(answers.count() > 0);
        QCOMPARE(value("isBusy"), true);
        QCOMPARE(value("isBusy", NITROKEY_PATH), false);
        model->changePassword(DEVICE_PATH, PASSWORD, "second");
        model->setName(DEVICE_PATH, "Work");
        model->setName(NITROKEY_PATH, "Home");

        QTRY_COMPARE(value("name", NITROKEY_PATH), "Home");
        HeldAnswers::stop();
        answers.release();
        QTRY_COMPARE(value("isBusy"), false);
        QVERIFY(m_key->hasPassword("first"));
        QCOMPARE(value("name"), "YubiKey 5 NFC");
    }

    void testForgetsProblemWhenUserTriesAgain()
    {
        const auto model = open();
        connectProtectedKey();
        QTRY_COMPARE(value("needsPassword"), true);
        model->enterPassword(DEVICE_PATH, "other");
        QTRY_VERIFY(!value("problem").toString().isEmpty());

        model->enterPassword(DEVICE_PATH, PASSWORD);

        QCOMPARE(value("problem"), QString());
        QTRY_COMPARE(value("status"), "Authorized");
        QCOMPARE(value("problem"), QString());
    }

    void testFollowsDaemon()
    {
        connectKey();
        const auto model = open();
        HeldAnswers answers;
        model->changePassword(DEVICE_PATH, QString(), PASSWORD);
        QTRY_VERIFY(answers.count() > 0);
        HeldAnswers::stop();
        answers.release();

        endDaemon();
        QTRY_COMPARE(model->state(), DevicesModel::State::Unavailable);
        QCOMPARE(model->rowCount(), 0);

        beginDaemon();
        QTRY_COMPARE(model->state(), DevicesModel::State::Ready);
        QTRY_COMPARE(model->rowCount(), 1);
        QCOMPARE(value("isBusy"), false);
    }

    void testTellsThatDaemonDoesNotRun()
    {
        endDaemon();

        const auto model = create();
        QCOMPARE(model->state(), DevicesModel::State::Loading);
        QTRY_COMPARE(model->state(), DevicesModel::State::Unavailable);

        beginDaemon();
        QTRY_COMPARE(model->state(), DevicesModel::State::Ready);
    }

    /// The old daemon runs until the next login
    void testRecognizesOldDaemon()
    {
        endDaemon();
        const auto old = offerOldDaemon();
        QVERIFY(old.get());

        const auto model = open();

        QVERIFY(model->isOutdated());
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(value("name", OldDaemon::KEY_PATH), "Work");
        QCOMPARE(value("iconName", OldDaemon::KEY_PATH), "yubikey-oath");
        QCOMPARE(value("status", OldDaemon::KEY_PATH), "Connected");
    }

    /// The answer of the daemon and its signals have to be read in the order in which it has sent them
    void testKnowsLastChange()
    {
        endDaemon();
        const auto old = offerOldDaemon();
        QVERIFY(old.get());
        old->changesNameAtOnce = true;

        for (int i = 0; i < 50; ++i) {
            const auto model = open();
            QTRY_COMPARE(value("name", OldDaemon::KEY_PATH), "Office");
            QTest::qWait(1);
            QCOMPARE(value("name", OldDaemon::KEY_PATH), "Office");
        }
    }

private:
    void endDaemon()
    {
        stopDaemon();
        QDBusConnection::sessionBus().unregisterService(OldDaemon::SERVICE);
    }

    void beginDaemon()
    {
        startDaemon();
        QDBusConnection::sessionBus().registerService(OldDaemon::SERVICE);
    }

    /// The window gets a connection of its own, because in its program there is no daemon
    std::unique_ptr<DevicesModel> create()
    {
        auto model = std::make_unique<DevicesModel>(QDBusConnection::connectToBus(m_session.busAddress(), "window"));
        m_model = model.get();
        new QAbstractItemModelTester(m_model, QAbstractItemModelTester::FailureReportingMode::QtTest, m_model);
        return model;
    }

    /// @return A model that has asked the daemon
    std::unique_ptr<DevicesModel> open()
    {
        auto model = create();
        if (!QTest::qWaitFor([&model] { return model->state() == DevicesModel::State::Ready; })) {
            qWarning("No answer from the daemon");
        }
        return model;
    }

    [[nodiscard]] QVariant value(const QByteArray &role, const QString &path = DEVICE_PATH) const
    {
        const QModelIndexList keys = m_model->match(m_model->index(0), DevicesModel::PathRole, path, 1, Qt::MatchExactly);
        return keys.value(0).data(m_model->roleNames().key(role, -1));
    }

    void connectProtectedKey(const QString &inWallet = {})
    {
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->setPassword(PASSWORD);
        if (!inWallet.isEmpty()) {
            m_wallet->setPassword("yubikey_" + KEY_ID, inWallet);
        }
        plugInKey();
        QTRY_VERIFY(isReady());
    }

    /// It runs until the pointer is gone
    std::unique_ptr<OldDaemon, void (*)(OldDaemon *)> offerOldDaemon()
    {
        return {m_session.offer<OldDaemon>(), [](OldDaemon *) { OldDaemon::stop(); }};
    }

    DevicesModel *m_model = nullptr;  ///< the last one
};

QTEST_MAIN(TestDevicesModel)
#include "test_devices_model.moc"
