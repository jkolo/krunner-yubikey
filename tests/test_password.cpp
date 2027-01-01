/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingReply>
#include <QScopeGuard>
#include <QTest>
#include <QThread>

#include <functional>
#include <memory>
#include <stop_token>
#include <thread>
#include <tuple>

#include <winscard.h>

#include "daemon/oath/oath_device.h"
#include "daemon/services/credential_service.h"
#include "daemon/services/device_registry.h"
#include "daemon/storage/oath_database.h"
#include "daemon/ui/error_text.h"
#include "helpers/daemon_test.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"
#include "shared/types/yubikey_value_types.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString PASSWORD = QStringLiteral("password");
const QByteArray CALCULATE_ALL = QByteArray::fromHex("00a40001");

/// @return What is wrong with the request
using Request = std::function<QString()>;

} // namespace

/// What the daemon knows about the password of a key, and what it tells when something goes wrong with it
class TestPassword : public DaemonTest
{
    Q_OBJECT

private Q_SLOTS:
    void testFollowsOtherPrograms_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("after");
        QTest::addColumn<bool>("away");
        for (const bool away : {false, true}) {
            const char *const when = away ? "while the key was away" : "while it was plugged in";
            QTest::addRow("set %s", when) << QString() << QStringLiteral("other") << away;
            QTest::addRow("changed %s", when) << PASSWORD << QStringLiteral("other") << away;
            QTest::addRow("removed %s", when) << PASSWORD << QString() << away;
        }
    }

    /// The user can also change the password with ykman, for example
    void testFollowsOtherPrograms()
    {
        QFETCH(const QString, before);
        QFETCH(const QString, after);
        QFETCH(const bool, away);
        connectKey({ACCOUNT}, before);
        QCOMPARE(requiresPassword(), !before.isEmpty());
        QCOMPARE(hasValidPassword(), true);

        if (away) {
            unplugKey();
        }
        m_key->setPassword(after);
        if (away) {
            plugInKey();
            QTRY_VERIFY(isReady());
        }
        copyCode();

        QTRY_COMPARE(requiresPassword(), !after.isEmpty());
        QTRY_COMPARE(hasValidPassword(), after.isEmpty());
        if (after.isEmpty()) {
            QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
        }
    }

    void testKnowsPasswordOfNewKey_data()
    {
        QTest::addColumn<QString>("password");
        QTest::addColumn<QString>("inWallet");
        QTest::addColumn<bool>("isValid");
        QTest::newRow("none") << QString() << QString() << true;
        QTest::newRow("in the wallet") << PASSWORD << PASSWORD << true;
        QTest::newRow("not in the wallet") << PASSWORD << QString() << false;
        QTest::newRow("another one in the wallet") << PASSWORD << QStringLiteral("other") << false;
        QTest::newRow("only in the wallet") << QString() << PASSWORD << true;
    }

    /// KRunner and the settings offer to enter the password if there is no valid one
    void testKnowsPasswordOfNewKey()
    {
        QFETCH(const QString, password);
        QFETCH(const QString, inWallet);
        QFETCH(const bool, isValid);
        if (!inWallet.isEmpty()) {
            m_wallet->setPassword(WALLET_ENTRY, inWallet);
        }

        connectUnknownKey(password);

        QCOMPARE(requiresPassword(), !password.isEmpty());
        QCOMPARE(hasValidPassword(), isValid);
        QTRY_COMPARE(hasAccount(ACCOUNT.name), isValid);
    }

    void testSavesPassword_data()
    {
        QTest::addColumn<QString>("password");
        QTest::addColumn<QString>("entered");
        QTest::addColumn<bool>("hasAccounts");
        QTest::addColumn<QString>("error");
        for (const bool hasAccounts : {true, false}) {
            const char *const key = hasAccounts ? "" : ", no accounts";
            QTest::addRow("right%s", key) << PASSWORD << PASSWORD << hasAccounts << QString();
            QTest::addRow("wrong%s", key) << PASSWORD << QStringLiteral("other") << hasAccounts << QStringLiteral("WrongPassword");
            QTest::addRow("not needed%s", key) << QString() << PASSWORD << hasAccounts << QString();
        }
    }

    void testSavesPassword()
    {
        QFETCH(const QString, password);
        QFETCH(const QString, entered);
        QFETCH(const bool, hasAccounts);
        QFETCH(const QString, error);
        connectUnknownKey(password, hasAccounts ? QList{ACCOUNT} : QList<VirtualAccount>());

        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {entered});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), error);
        QTRY_COMPARE(hasValidPassword(), error.isEmpty());
        QCOMPARE(requiresPassword(), !password.isEmpty());
        QCOMPARE(m_wallet->password(WALLET_ENTRY), error.isEmpty() ? password : QString());
        if (hasAccounts && error.isEmpty()) {
            QTRY_VERIFY(hasAccount(ACCOUNT.name));
        }
    }

    void testKeepsRightPassword()
    {
        connectKey({ACCOUNT}, PASSWORD);

        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"other"});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QStringLiteral("WrongPassword"));
        QCOMPARE(hasValidPassword(), true);
        copyCode();
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    void testChangesPassword_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("entered");
        QTest::addColumn<QString>("after");
        QTest::addColumn<QString>("error");
        const QString other = QStringLiteral("other");
        QTest::newRow("set") << QString() << QString() << other << QString();
        QTest::newRow("changed") << PASSWORD << PASSWORD << other << QString();
        QTest::newRow("removed") << PASSWORD << PASSWORD << QString() << QString();
        QTest::newRow("changed with the wrong one") << PASSWORD << other << other << QStringLiteral("WrongPassword");
        QTest::newRow("removed with the wrong one") << PASSWORD << other << QString() << QStringLiteral("WrongPassword");
        QTest::newRow("changed without the old one") << PASSWORD << QString() << other << QStringLiteral("PasswordRequired");
    }

    void testChangesPassword()
    {
        QFETCH(const QString, before);
        QFETCH(const QString, entered);
        QFETCH(const QString, after);
        QFETCH(const QString, error);
        connectKey({ACCOUNT}, before);

        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE, "ChangePassword", {entered, after});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), error);
        const QString password = error.isEmpty() ? after : before;
        QVERIFY(m_key->hasPassword(password));
        QTRY_COMPARE(m_wallet->password(WALLET_ENTRY), password);
        QTRY_COMPARE(requiresPassword(), !password.isEmpty());
        QCOMPARE(hasValidPassword(), true);
        copyCode();
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    /// The settings also show this for a key that is not there
    void testRemembersWhetherKeyHasPassword_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("after");
        QTest::newRow("set") << QString() << PASSWORD;
        QTest::newRow("removed") << PASSWORD << QString();
    }

    void testRemembersWhetherKeyHasPassword()
    {
        QFETCH(const QString, before);
        QFETCH(const QString, after);
        connectKey({ACCOUNT}, before);
        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE, "ChangePassword", {before, after});
        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QString());

        stopDaemon();
        VirtualPcsc::unplug(READER);
        startDaemon();

        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(DEVICE_PATH));
        QCOMPARE(requiresPassword(), !after.isEmpty());
    }

    void testNeedsKey_data()
    {
        QTest::addColumn<QDBusMessage>("request");
        QTest::newRow("save") << message(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"other"});
        QTest::newRow("change") << message(DEVICE_PATH, DEVICE, "ChangePassword", {PASSWORD, "other"});
    }

    void testNeedsKey()
    {
        QFETCH(const QDBusMessage, request);
        connectKey({ACCOUNT}, PASSWORD);
        unplugKey();

        const QDBusPendingCall reply = QDBusConnection("client").asyncCall(request);

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QStringLiteral("CardGone"));
        QCOMPARE(m_wallet->password(WALLET_ENTRY), PASSWORD);
    }

    void testStoresNoPasswordOfForgottenKey_data()
    {
        QTest::addColumn<QDBusMessage>("request");
        QTest::addColumn<QByteArray>("lastCommand");
        QTest::newRow("save") << message(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {PASSWORD}) << QByteArray::fromHex("00a3");
        QTest::newRow("change") << message(DEVICE_PATH, DEVICE, "ChangePassword", {PASSWORD, "other"}) << QByteArray::fromHex("0003");
    }

    /// The user can click "Forget" while the key has not answered yet
    void testStoresNoPasswordOfForgottenKey()
    {
        QFETCH(const QDBusMessage, request);
        QFETCH(const QByteArray, lastCommand);
        connectKey({ACCOUNT}, PASSWORD);
        HeldAnswers answers(lastCommand);
        const QDBusPendingCall reply = QDBusConnection("client").asyncCall(request);
        QTRY_COMPARE(answers.count(), 1);
        call(DEVICE_PATH, DEVICE, "Forget", {});
        QTRY_COMPARE(m_wallet->password(WALLET_ENTRY), QString());

        answers.release();

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QString());
        QTRY_COMPARE(m_wallet->password(WALLET_ENTRY), QString());
        QTest::qWait(50);  // in which nothing must be stored
        QCOMPARE(m_wallet->password(WALLET_ENTRY), QString());
    }

    /// Then it cannot tell whether the key was forgotten meanwhile
    void testSavesPasswordWithoutDatabase()
    {
        restartWithoutDatabase();
        connectUnknownKey(PASSWORD);

        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {PASSWORD});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QString());
        QTest::qWait(50);  // in which it must not be deleted again
        QCOMPARE(m_wallet->password(WALLET_ENTRY), PASSWORD);
    }

    void testWorksWithoutWallet_data()
    {
        QTest::addColumn<QString>("interface");
        QTest::addColumn<QString>("method");
        QTest::addColumn<QVariantList>("arguments");
        QTest::newRow("save") << DEVICE_SESSION << "SavePassword" << QVariantList{PASSWORD};
        QTest::newRow("change") << DEVICE << "ChangePassword" << QVariantList{PASSWORD, "other"};
    }

    /// Users can switch KWallet off or refuse to open it. Then they have to enter the password every time.
    void testWorksWithoutWallet()
    {
        QFETCH(const QString, interface);
        QFETCH(const QString, method);
        QFETCH(const QVariantList, arguments);
        m_wallet->stayClosed();
        connectUnknownKey(PASSWORD);
        QCOMPARE(hasValidPassword(), false);

        const QDBusPendingCall reply = call(DEVICE_PATH, interface, method, arguments);

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QStringLiteral("PasswordNotSaved"));
        QTRY_COMPARE(hasValidPassword(), true);
        QTRY_VERIFY(hasAccount(ACCOUNT.name));
        copyCode();
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    /// Each window that asks for the password of the wallet needs an answer
    void testAsksForWalletOnce()
    {
        const QString otherPath = QStringLiteral("/pl/jkolo/yubikey/oath/devices/dev_00000000000000ff");
        const auto other = std::make_shared<VirtualYubiKey>(QStringLiteral("00000000000000ff"));
        other->setPassword(PASSWORD);
        m_wallet->stayClosed();
        m_wallet->timesOpened = 0;

        connectUnknownKey(PASSWORD);
        VirtualPcsc::plugIn(QStringLiteral("other reader"), other);
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(otherPath));
        QTRY_COMPARE(state(otherPath), DeviceState::Ready);
        QTRY_COMPARE(property(DEVICE_SESSION, "HasValidPassword", otherPath).toBool(), false);
        unplugKey();
        plugInKey();
        QTRY_COMPARE(state(), DeviceState::Ready);

        QCOMPARE(m_wallet->timesOpened.load(), 1);

        // Now it is the user who wants something
        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {PASSWORD});
        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QStringLiteral("PasswordNotSaved"));
        QCOMPARE(m_wallet->timesOpened.load(), 2);
    }

    /// Then nobody has to be asked
    void testUsesWalletThatOtherProgramHasOpened()
    {
        m_wallet->setPassword(WALLET_ENTRY, PASSWORD);
        m_wallet->stayClosed();
        connectUnknownKey(PASSWORD);
        QCOMPARE(hasValidPassword(), false);
        unplugKey();
        m_wallet->openForOthers();

        plugInKey();

        QTRY_VERIFY(hasAccount(ACCOUNT.name));
        QCOMPARE(hasValidPassword(), true);
    }

    void testForgetsKeyWhileWalletIsLocked()
    {
        connectKey({ACCOUNT}, PASSWORD);
        m_wallet->lock();
        const std::jthread user([this](const std::stop_token &stopped) {
            for (int i = 0; i < 300 && !stopped.stop_requested(); ++i) {
                QThread::msleep(10);
            }
            m_wallet->unlock();
        });
        bool isForgotten = false;
        connect(tools().registry, &DeviceRegistry::deviceForgotten, this, [&isForgotten] { isForgotten = true; });

        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE, "Forget", {});

        QTRY_VERIFY(reply.isFinished());
        QVERIFY(isForgotten);
        QVERIFY(m_wallet->isLocked());
        m_wallet->unlock();
        QTRY_COMPARE(state(), DeviceState::Ready);  // because it is still plugged in
        QCOMPARE(hasValidPassword(), false);
        QCOMPARE(m_wallet->password(WALLET_ENTRY), QString());
    }

    /// The user has refused to open the wallet, and there is nothing in it about this key
    void testForgetsKeyWithoutPasswordWithoutWallet()
    {
        m_wallet->stayClosed();
        connectKey({ACCOUNT});
        QTRY_VERIFY(m_wallet->timesOpened > 0);  // for the permission to type
        QTest::qWait(100);
        m_wallet->timesOpened = 0;
        bool isForgotten = false;
        connect(tools().registry, &DeviceRegistry::deviceForgotten, this, [&isForgotten] { isForgotten = true; });

        call(DEVICE_PATH, DEVICE, "Forget", {});

        QTRY_VERIFY(isForgotten);
        QTRY_COMPARE(state(), DeviceState::Ready);
        QTest::qWait(100);
        QCOMPARE(m_wallet->timesOpened.load(), 0);
    }

    /// The user has wanted to get rid of the password, too
    void testForgetsPasswordAsSoonAsWalletOpens()
    {
        connectKey({ACCOUNT}, PASSWORD);
        m_wallet->stayClosed();
        bool isForgotten = false;
        connect(tools().registry, &DeviceRegistry::deviceForgotten, this, [&isForgotten] { isForgotten = true; });
        call(DEVICE_PATH, DEVICE, "Forget", {});
        QTRY_VERIFY(isForgotten);
        unplugKey();
        m_wallet->openForOthers();

        plugInKey();

        QTRY_COMPARE(state(), DeviceState::Ready);
        QCOMPARE(hasValidPassword(), false);
        QCOMPARE(m_wallet->password(WALLET_ENTRY), QString());
    }

    void testKeepsPasswordEnteredMeanwhile_data()
    {
        QTest::addColumn<QString>("inWallet");
        QTest::addColumn<QString>("interface");
        QTest::addColumn<QString>("method");
        QTest::addColumn<QVariantList>("arguments");
        QTest::addColumn<quint8>("lastCommand");
        QTest::addColumn<QString>("password");
        QTest::newRow("saved") << "outdated" << DEVICE_SESSION << "SavePassword" << QVariantList{PASSWORD}
                               << quint8{0xA3} << PASSWORD;
        QTest::newRow("changed") << PASSWORD << DEVICE << "ChangePassword" << QVariantList{PASSWORD, "new"}
                                 << quint8{0x03} << "new";
    }

    /// KWallet can wait long for its own password. What the user enters for the key in the meantime is newer.
    void testKeepsPasswordEnteredMeanwhile()
    {
        QFETCH(const QString, interface);
        QFETCH(const QString, method);
        QFETCH(const QVariantList, arguments);
        QFETCH(const quint8, lastCommand);
        QFETCH(const QString, password);
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->setPassword(PASSWORD);
        m_key->addAccount(ACCOUNT);
        QFETCH(const QString, inWallet);
        m_wallet->setPassword(WALLET_ENTRY, inWallet);
        m_wallet->lock();
        plugInKey();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(DEVICE_PATH));
        QTRY_COMPARE(state(), DeviceState::Authenticating);

        const QDBusPendingCall reply = call(DEVICE_PATH, interface, method, arguments);
        QTRY_VERIFY(!m_key->commands(lastCommand).isEmpty());
        m_wallet->unlock();

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QString());
        QTRY_VERIFY(hasAccount(ACCOUNT.name));
        QCOMPARE(hasValidPassword(), true);
        QCOMPARE(m_wallet->password(WALLET_ENTRY), password);
        copyCode();
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    void testGivesCodesWhileWalletIsLocked_data()
    {
        QTest::addColumn<QString>("interface");
        QTest::addColumn<QString>("method");
        QTest::addColumn<QVariantList>("arguments");
        QTest::addColumn<quint8>("lastCommand");
        QTest::newRow("save") << DEVICE_SESSION << "SavePassword" << QVariantList{PASSWORD} << quint8{0xA3};
        QTest::newRow("change") << DEVICE << "ChangePassword" << QVariantList{PASSWORD, "new"} << quint8{0x03};
    }

    /// The key has accepted the password, so nothing else has to wait until the user has unlocked KWallet
    void testGivesCodesWhileWalletIsLocked()
    {
        QFETCH(const QString, interface);
        QFETCH(const QString, method);
        QFETCH(const QVariantList, arguments);
        QFETCH(const quint8, lastCommand);
        connectKey({ACCOUNT}, PASSWORD);
        m_wallet->lock();
        const auto openWallet = qScopeGuard([this] { m_wallet->unlock(); });
        const qsizetype commands = m_key->commands(lastCommand).size();
        const QDBusPendingCall reply = call(DEVICE_PATH, interface, method, arguments);
        QTRY_VERIFY(m_key->commands(lastCommand).size() > commands);

        copyCode();

        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
        QVERIFY(!reply.isFinished());
        m_wallet->unlock();
        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QString());
    }

    void testSaysThatNitrokeyHasNoPasswords()
    {
        VirtualPcsc::plugIn(NITROKEY_READER, std::make_shared<VirtualNitrokey>(KEY_ID));
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(NITROKEY_PATH));

        const QDBusPendingCall reply = call(NITROKEY_PATH, DEVICE, "ChangePassword", {"", PASSWORD});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QStringLiteral("NotSupported"));
    }

    void testDeletesLastAccount_data()
    {
        QTest::addColumn<QString>("password");
        QTest::newRow("no password") << QString();
        QTest::newRow("password") << PASSWORD;
    }

    /// An empty list must not be taken for a wrong password
    void testDeletesLastAccount()
    {
        QFETCH(const QString, password);
        connectKey({ACCOUNT}, password);
        HeldAnswers list(CALCULATE_ALL);
        std::ignore = tools().credentials->deleteCredential(KEY_ID, ACCOUNT_NAME);
        QTRY_COMPARE(list.count(), 1);
        QTest::qWait(50);  // until the daemon knows that the account was deleted

        list.release();

        QTRY_VERIFY(!hasAccount(ACCOUNT.name));
        QCOMPARE(hasValidPassword(), true);
    }

    void testTellsWhenListCannotBeRead_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::newRow("error") << QByteArray::fromHex("6f00");
        QTest::newRow("cut off") << QByteArray::fromHex("710a9000");
    }

    /// A key that does not answer is not an empty key
    void testTellsWhenListCannotBeRead()
    {
        QFETCH(const QByteArray, answer);
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        connectKey({ACCOUNT}, PASSWORD);
        OathDatabase database;
        QVERIFY(database.isOpen());
        QTRY_VERIFY(!database.credentials(KEY_ID).isEmpty());
        unplugKey();
        VirtualPcsc::setAnswerHook([answer](const QByteArray &command, QByteArray &answerOfKey) {
            if (command.startsWith(CALCULATE_ALL)) {
                answerOfKey = answer;
            }
        });

        plugInKey();

        QTRY_COMPARE(state(), DeviceState::Error);
        QVERIFY(!property(DEVICE_SESSION, "StateMessage").toString().isEmpty());
        QCOMPARE(hasValidPassword(), true);
        QVERIFY(!database.credentials(KEY_ID).isEmpty());

        VirtualPcsc::setAnswerHook({});
        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {PASSWORD});  // reads the list again
        QTRY_VERIFY(reply.isFinished());
        QTRY_COMPARE(state(), DeviceState::Ready);
        QCOMPARE(property(DEVICE_SESSION, "StateMessage").toString(), QString());
    }

    void testRefusesRequestsUntilPasswordIsKnown_data()
    {
        QTest::addColumn<Request>("request");
        QTest::newRow("add an account") << Request([] {
            const QDBusPendingReply<AddCredentialResult> reply =
                call(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false});
            return QTest::qWaitFor([&reply] { return reply.isFinished(); }) ? reply.value().message : QString();
        });
        QTest::newRow("calculate a code") << Request([this] { return errorText(calculateCode(ACCOUNT.name).error()); });
        QTest::newRow("delete an account") << Request([this] {
            const auto deleted = tools().credentials->deleteCredential(KEY_ID, ACCOUNT_NAME);
            return QTest::qWaitFor([&deleted] { return deleted.isFinished(); }) ? errorText(deleted.result().error()) : QString();
        });
    }

    /// Or else KRunner would ask for a password that is in KWallet
    void testRefusesRequestsUntilPasswordIsKnown()
    {
        QFETCH(const Request, request);
        m_wallet->setPassword(WALLET_ENTRY, PASSWORD);
        m_wallet->lock();
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->setPassword(PASSWORD);
        m_key->addAccount(ACCOUNT);
        plugInKey();
        QTRY_COMPARE(state(), DeviceState::Authenticating);

        QCOMPARE(request(), "The device is not ready yet. Try again in a moment.");

        QCOMPARE(hasValidPassword(), true);
        m_wallet->unlock();
        QTRY_VERIFY(hasAccount(ACCOUNT.name));
        QCOMPARE(hasValidPassword(), true);
        QCOMPARE(writes(), 0);
    }

    /// Or else the user would have to unlock KWallet right after login, although no key is plugged in
    void testDoesNotOpenWalletForUnpluggedKey()
    {
        connectKey({ACCOUNT}, PASSWORD);
        stopDaemon();
        VirtualPcsc::unplug(READER);
        m_wallet->timesOpened = 0;

        startDaemon();

        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(DEVICE_PATH));
        QCOMPARE(requiresPassword(), true);
        QCOMPARE(hasValidPassword(), true);  // nobody has asked for it yet
        QCOMPARE(m_wallet->timesOpened.load(), 0);
    }

    void testForgetsWrongPasswordOfUnpluggedKey()
    {
        connectUnknownKey(PASSWORD);
        QCOMPARE(hasValidPassword(), false);

        unplugKey();

        QTRY_COMPARE(hasValidPassword(), true);
    }

    void testTellsWhyWaitingActionFails_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<long>("error");
        QTest::addColumn<QString>("password");
        QTest::addColumn<QString>("text");
        QTest::newRow("broken") << QByteArray::fromHex("6f00") << SCARD_S_SUCCESS << QString() << "Unexpected answer from the device (0x6f00)";
        QTest::newRow("locked") << QByteArray() << SCARD_S_SUCCESS << PASSWORD << "Enter the password of the device first";
        QTest::newRow("busy") << QByteArray() << SCARD_E_SHARING_VIOLATION << QString() << "Another application is using the device";
    }

    /// Or else the daemon would go on waiting, and then tell that the key was missing
    void testTellsWhyWaitingActionFails()
    {
        QFETCH(const QByteArray, answer);
        QFETCH(const long, error);
        QFETCH(const QString, password);
        QFETCH(const QString, text);
        rememberAccountOfUnpluggedKey();
        m_key->setPassword(password);
        VirtualPcsc::setErrorHook([error](const QByteArray &command) { return command.startsWith(CALCULATE_ALL) ? error : SCARD_S_SUCCESS; });
        VirtualPcsc::setAnswerHook([answer](const QByteArray &command, QByteArray &reply) {
            if (!answer.isEmpty() && command.startsWith(CALCULATE_ALL)) {
                reply = answer;
            }
        });
        copyCode();
        QTRY_VERIFY(!m_notifications->texts().isEmpty());

        plugInKey();

        QTRY_VERIFY(isReady() || state() == DeviceState::Error);
        QTRY_COMPARE(m_notifications->texts().last(), text);
    }

    void testActionStillWaitsIfKeyIsUnpluggedAgain_data()
    {
        QTest::addColumn<bool>("isNfc");
        QTest::newRow("in a USB port") << false;
        QTest::newRow("on an NFC reader") << true;
    }

    void testActionStillWaitsIfKeyIsUnpluggedAgain()
    {
        QFETCH(const bool, isNfc);
        rememberAccountOfUnpluggedKey();
        copyCode();
        QTRY_VERIFY(!m_notifications->texts().isEmpty());
        if (isNfc) {
            // Such a reader only tells that the key is gone after the exchange has failed
            VirtualPcsc::setErrorHook([](const QByteArray &command) {
                return command.startsWith(CALCULATE_ALL) ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS;
            });
            plugInKey();
            QTRY_COMPARE(state(), DeviceState::Error);
            VirtualPcsc::setErrorHook({});
            unplugKey();
        } else {
            HeldAnswers accounts(CALCULATE_ALL);
            plugInKey();
            QTRY_COMPARE(accounts.count(), 1);
            unplugKey();
            accounts.release();
        }

        plugInKey();

        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    /// Another program that uses the key does not make the password wrong
    void testWaitsForOtherProgram()
    {
        connectKey({ACCOUNT}, PASSWORD);
        VirtualPcsc::setCardsInUse(true);
        const auto freeCards = qScopeGuard([] { VirtualPcsc::setCardsInUse(false); });

        copyCode();

        QTRY_VERIFY(VirtualPcsc::isCardAwaited());
        QTest::qWait(100);  // in which nothing must happen
        QCOMPARE(state(), DeviceState::Ready);
        QCOMPARE(hasValidPassword(), true);
        VirtualPcsc::setCardsInUse(false);
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

private:
    static inline const VirtualAccount ACCOUNT = {.name = "GitHub:user", .type = OathType::HOTP};
    static inline const QString ACCOUNT_NAME = QString::fromUtf8(ACCOUNT.name);
    static inline const QString FIRST_CODE = QStringLiteral("755224");  // RFC 4226, appendix D
    static inline const QString WALLET_ENTRY = QStringLiteral("yubikey_") + KEY_ID;

    /// Plugs in a key without telling KWallet its password
    void connectUnknownKey(const QString &password, const QList<VirtualAccount> &accounts = {ACCOUNT})
    {
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->setPassword(password);
        for (const VirtualAccount &account : accounts) {
            m_key->addAccount(account);
        }
        plugInKey();
        QTRY_VERIFY(isReady());
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(DEVICE_PATH));
    }

    /// KRunner then offers the account although the key is not there
    void rememberAccountOfUnpluggedKey()
    {
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        connectKey({ACCOUNT});
        unplugKey();
        QVERIFY(hasAccount(ACCOUNT.name));
    }

    static void copyCode() { choose(ACCOUNT.name, "copy"); }

    static bool requiresPassword() { return property(DEVICE, "RequiresPassword").toBool(); }
    static bool hasValidPassword() { return property(DEVICE_SESSION, "HasValidPassword").toBool(); }
    /// @return The last part of the name of the error, and nothing if the call has succeeded
    static QString errorOf(const QDBusPendingCall &reply)
    {
        if (!reply.isError()) {
            return reply.reply().arguments().value(0).toBool() ? QString() : QStringLiteral("no reason");
        }
        return reply.error().name().section(QLatin1Char('.'), -1);
    }
};

QTEST_MAIN(TestPassword)
#include "test_password.moc"
