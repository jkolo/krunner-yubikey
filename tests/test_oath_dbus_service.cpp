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
#include <QDBusVariant>
#include <QDeadlineTimer>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <QThreadPool>
#include <QWidget>
#include <QtEndian>

#include <algorithm>
#include <functional>
#include <memory>
#include <thread>

#include "daemon/oath/oath_device.h"
#include "daemon/oath_error.h"
#include "daemon/services/credential_service.h"
#include "daemon/services/oath_service.h"
#include "daemon/storage/oath_database.h"
#include "helpers/daemon_test.h"
#include "helpers/log_capture.h"
#include "helpers/outcome.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

/// This time step began in 2017 and ends in 2065, so a code stays the same during a test: the one for count 1
constexpr int LONG_PERIOD = 1500000000;

const QString ACCOUNT = QStringLiteral("GitHub:user");

using Request = std::function<void(CredentialService &)>;

} // namespace

class TestOathDBusService : public DaemonTest
{
    Q_OBJECT

private Q_SLOTS:
    /// main() does this when another daemon is already running
    void testStopsBeforeItWasRunning()
    {
        stopDaemon();
    }

    /// The settings window compares it with what it needs, because an older daemon can still run after an update
    void testTellsVersionOfItsInterfaces()
    {
        const QDBusPendingReply<QVariantMap> manager =
            call("/pl/jkolo/yubikey/oath", PROPERTIES, "GetAll", {"pl.jkolo.yubikey.oath.Manager"});

        QTRY_VERIFY(manager.isFinished());
        QCOMPARE(manager.value().value("ApiVersion"), 1U);
    }

    void testStopsWithKey()
    {
        connectKey();

        stopDaemon();
    }

    void testStopsWithOpenDialog()
    {
        connectKey();
        call(DEVICE_PATH, DEVICE, "AddCredential", {"", "", "", "", 0, 0, 0, false});
        QTRY_VERIFY(hasOpenWindow());

        stopDaemon();

        QVERIFY(!hasOpenWindow());
    }

    void testFinishesRequestBeforeItStops_data()
    {
        QTest::addColumn<QDBusMessage>("request");
        QTest::newRow("save password") << message(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"password"});
        QTest::newRow("change password") << message(DEVICE_PATH, DEVICE, "ChangePassword", {"", "password"});
        QTest::newRow("add credential")
            << message(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false});
    }

    void testFinishesRequestBeforeItStops()
    {
        QFETCH(const QDBusMessage, request);
        connectKey();
        HeldAnswers answers;
        const QDBusPendingCall reply = QDBusConnection("client").asyncCall(request);
        QTRY_VERIFY(answers.count() > 0);
        const std::jthread key([&answers] {
            QThread::msleep(200);
            answers.release();
        });

        stopDaemon();

        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
    }

    void testStoresResultOfRequestThatEndsWhileItStops()
    {
        connectKey();
        OathDatabase database;
        QVERIFY(database.initialize());
        QVERIFY(database.setRequiresPassword(KEY_ID, true));
        HeldAnswers answers;
        call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"password"});  // the key has none, which is what gets stored
        QTRY_VERIFY(answers.count() > 0);
        const std::jthread key([&answers] {
            QThread::msleep(200);
            answers.release();
        });

        stopDaemon();

        QVERIFY(!database.getDevice(KEY_ID)->requiresPassword);
    }

    void testAnswersWhileKeyIsBusy_data()
    {
        testFinishesRequestBeforeItStops_data();
    }

    /// Only what needs the key may wait for it. The main thread does not.
    void testAnswersWhileKeyIsBusy()
    {
        QFETCH(const QDBusMessage, request);
        connectKey();
        HeldAnswers answers;
        choose("GitHub:user", "copy");
        QTRY_COMPARE(answers.count(), 1);
        QSemaphore answered;
        const std::jthread emergencyExit([&answers, &answered] {
            if (!answered.tryAcquire(1, 5000)) {
                answers.release();
            }
        });

        const QDBusPendingCall reply = QDBusConnection("client").asyncCall(request);

        const QDBusPendingCall state = call(DEVICE_PATH, PROPERTIES, "Get", {DEVICE_SESSION, "State"});
        QTRY_VERIFY(state.isFinished());
        const int answersUntilThen = answers.count();
        answered.release();
        answers.release();
        QCOMPARE(answersUntilThen, 1);
        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
    }

    /// The pool of threads that everybody in the process shares has as many as the computer has cores
    void testWorksWhileOtherKeysAreBusy()
    {
        auto *const threads = QThreadPool::globalInstance();
        const auto restoreThreads = qScopeGuard([threads, count = threads->maxThreadCount()] { threads->setMaxThreadCount(count); });
        threads->setMaxThreadCount(1);
        HeldAnswers answers(QByteArray::fromHex("00a40001"));
        VirtualPcsc::plugIn(QStringLiteral("other reader"), std::make_shared<VirtualYubiKey>(QStringLiteral("00000000000000ff")));
        QTRY_COMPARE(answers.count(), 1);
        HeldAnswers::stop();

        connectKey();
        const auto deleted = service()->getCredentialService()->deleteCredential(KEY_ID, ACCOUNT);

        QTRY_VERIFY(deleted.isFinished());
        QCOMPARE(outcome(deleted.result()), "success");
        QTRY_VERIFY(!hasAccount(ACCOUNT.toUtf8()));
        answers.release();
    }

    /// Each request first looks whether the name is free. A YubiKey would overwrite the first account without asking.
    void testAddsAccountOnce()
    {
        connectKey();
        const OathCredentialData account{.name = "new", .secret = "JBSWY3DPEHPK3PXP"};
        const auto add = [this, &account] {
            return service()->getCredentialService()->addCredential(KEY_ID, account, OathDevice::IfExists::Refuse);
        };

        const QFuture<OathResult<QString>> first = add();
        const QFuture<OathResult<QString>> second = add();

        QTRY_VERIFY(first.isFinished() && second.isFinished());
        QCOMPARE(outcome(first.result()), "success");
        QCOMPARE(outcome(second.result()), "AlreadyExists");
        QCOMPARE(writes(), 1);
    }

    /// Different every time, so it can only show that something is wrong
    void testSurvivesUnpluggingDuringRequests()
    {
        connectKey({{.name = "GitHub:user"}, {.name = "GitLab:user", .type = OathType::HOTP}});
        VirtualPcsc::setCommandHook([] { QThread::msleep(5); });
        const QList<QDBusMessage> requests = {
            message(RUNNER_PATH, RUNNER, "Match", {"github"}),
            message(RUNNER_PATH, RUNNER, "Run", {QStringLiteral("yubikey_%1_GitHub:user").arg(KEY_ID), "copy"}),
            message(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"password"}),
            message(DEVICE_PATH, DEVICE, "ChangePassword", {"", ""}),
            message(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false}),
        };
        auto *const random = QRandomGenerator::global();
        bool pluggedIn = true;

        for (const QDeadlineTimer end(2000); !end.hasExpired();) {
            if (random->bounded(3) == 0) {
                pluggedIn = !pluggedIn;
                pluggedIn ? plugInKey() : VirtualPcsc::unplug(READER);
            } else {
                QDBusConnection("client").asyncCall(requests.at(random->bounded(requests.size())));
            }
            QTest::qWait(random->bounded(30));
        }

        if (!pluggedIn) {
            plugInKey();
        }
        // None of the requests was for this account, so the daemon has to ask the key, which counts these codes. A request
        // can still fail as long as the daemon has not noticed that the key was replugged.
        QTRY_VERIFY_WITH_TIMEOUT(calculateCode("GitLab:user").has_value(), 10000);
    }

    void testKeepsDeviceDuringRequest_data()
    {
        QTest::addColumn<Request>("request");
        QTest::newRow("calculate a code") << Request([](CredentialService &service) { std::ignore = service.calculateCode(KEY_ID, ACCOUNT); });
        QTest::newRow("delete an account") << Request([](CredentialService &service) { std::ignore = service.deleteCredential(KEY_ID, ACCOUNT); });
        QTest::newRow("add an account")
            << Request([](auto &) { call(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false}); });
        QTest::newRow("save password") << Request([](auto &) { call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"password"}); });
        QTest::newRow("change password") << Request([](auto &) { call(DEVICE_PATH, DEVICE, "ChangePassword", {"", "password"}); });
    }

    /// The key is removed while a worker waits for its answer
    void testKeepsDeviceDuringRequest()
    {
        QFETCH(const Request, request);
        connectKey();
        const QPointer<OathDevice> key = device();
        HeldAnswers answers;
        request(*service()->getCredentialService());
        QTRY_COMPARE(answers.count(), 1);

        unplugKey();

        QTest::qWait(50);
        QVERIFY(key);
        answers.release();
        QTRY_VERIFY(!key);
    }

    /// The last answer to the old connection comes while the new one still waits for the password from KWallet
    void testLateAnswerDoesNotConcernReturnedKey()
    {
        connectKey({{.name = "GitHub:user"}}, "password");
        HeldAnswers answers(QByteArray::fromHex("0002"));
        const auto deleted = service()->getCredentialService()->deleteCredential(KEY_ID, ACCOUNT);
        QTRY_COMPARE(answers.count(), 1);
        unplugKey();
        m_wallet->lock();
        plugInKey();
        QTRY_COMPARE(state(), DeviceState::Authenticating);

        answers.release();

        QTRY_VERIFY(deleted.isFinished());
        QCOMPARE(outcome(deleted.result()), "success");
        QTest::qWait(100);
        QCOMPARE(state(), DeviceState::Authenticating);
        m_wallet->unlock();
        QTRY_COMPARE(state(), DeviceState::Ready);
        QTRY_VERIFY(!hasAccount(ACCOUNT.toUtf8()));
    }

    void testNeedsKey()
    {
        connectKey();
        unplugKey();

        QCOMPARE(outcome(calculateCode("GitHub:user")), "CardGone");
        const auto deleted = service()->getCredentialService()->deleteCredential(KEY_ID, ACCOUNT);
        QTRY_VERIFY(deleted.isFinished());
        QCOMPARE(outcome(deleted.result()), "CardGone");
    }

    /// Otherwise the user would have to plug it in again, and nothing would tell them so
    void testForgottenKeyComesBackAsNewOne()
    {
        connectKey({{.name = "GitHub:user"}}, "password");
        const QString defaultName = property(DEVICE, "Name").toString();
        QDBusConnection("client").asyncCall(message(DEVICE_PATH, PROPERTIES, "Set", {DEVICE, "Name", QVariant::fromValue(QDBusVariant("My key"))}));
        QTRY_COMPARE(property(DEVICE, "Name").toString(), "My key");

        call(DEVICE_PATH, DEVICE, "Forget", {});

        QTRY_COMPARE(property(DEVICE, "Name").toString(), defaultName);
        QTRY_COMPARE(state(), DeviceState::Ready);
        QCOMPARE(property(DEVICE_SESSION, "HasValidPassword").toBool(), false);
    }

    void testKeyCanBeForgottenWhileItWorks_data()
    {
        QTest::addColumn<QDBusMessage>("request");
        QTest::newRow("save password") << message(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"password"});
        QTest::newRow("change password") << message(DEVICE_PATH, DEVICE, "ChangePassword", {"", "password"});
    }

    /// "Forget" deletes the D-Bus object while a worker waits for the key
    void testKeyCanBeForgottenWhileItWorks()
    {
        QFETCH(const QDBusMessage, request);
        connectKey();
        HeldAnswers answers;
        const QDBusPendingCall reply = QDBusConnection("client").asyncCall(request);
        QTRY_VERIFY(answers.count() > 0);
        call(DEVICE_PATH, DEVICE, "Forget", {});
        QTRY_VERIFY(!QDBusConnection::sessionBus().objectRegisteredAt(DEVICE_PATH));

        answers.release();

        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
    }

    /// A worker can report a state at the moment when the key is unplugged
    void testIgnoresLateStateOfUnpluggedKey()
    {
        connectKey();
        unplugKey();
        HeldAnswers accounts(QByteArray::fromHex("00a40001"));  // CALCULATE ALL
        plugInKey();
        QTRY_COMPARE(accounts.count(), 1);
        QCOMPARE(property(DEVICE_SESSION, "State").toInt(), static_cast<int>(DeviceState::FetchingCredentials));
        unplugKey();

        accounts.release();

        QTest::qWait(50);
        QCOMPARE(property(DEVICE_SESSION, "State").toInt(), static_cast<int>(DeviceState::Disconnected));
    }

    /// cleanup() checks that the GUI thread does not wait for the key
    void testCopiesCodeWhenKeyComesBack()
    {
        // Or else a key that is not there has no credentials
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        connectKey({{.name = "GitHub:user", .type = OathType::HOTP}});
        OathDatabase database;
        QVERIFY(database.initialize());
        QTRY_VERIFY(!database.getCredentials(KEY_ID).isEmpty());
        unplugKey();

        const QDBusPendingCall reply = choose("GitHub:user", "copy");
        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
        plugInKey();

        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("755224"));
    }

    void testForgetsAccountsWhenCacheIsSwitchedOff_data()
    {
        QTest::addColumn<bool>("running");
        QTest::newRow("while the daemon runs") << true;
        QTest::newRow("while it does not run") << false;
    }

    void testForgetsAccountsWhenCacheIsSwitchedOff()
    {
        QFETCH(const bool, running);
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        connectKey();
        OathDatabase database;
        QVERIFY(database.initialize());
        QTRY_VERIFY(!database.getCredentials(KEY_ID).isEmpty());

        if (!running) {
            stopDaemon();
        }
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(false); });
        if (!running) {
            startDaemon();
        }

        QVERIFY(database.getCredentials(KEY_ID).isEmpty());
    }

    void testHidesAccountsOfUnpluggedKeyWhenCacheIsSwitchedOff()
    {
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        connectKey();
        unplugKey();
        QVERIFY(hasAccount("GitHub:user"));

        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(false); });

        QTRY_VERIFY(!hasAccount("GitHub:user"));
    }

    void testRemembersAccountsOfPluggedInKeyWhenCacheIsSwitchedOn()
    {
        connectKey();

        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });

        unplugKey();
        QTest::qWait(50);  // in which nothing must disappear
        QVERIFY(hasAccount("GitHub:user"));
    }

    /// The user can add and delete accounts right after plugging in the key
    void testRemembersAccountsOfKey()
    {
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        connectKey({{.name = "GitHub:user"}});
        OathDatabase database;
        QVERIFY(database.initialize());
        const auto remembered = [&database] {
            QStringList names;
            for (const OathCredential &account : database.getCredentials(KEY_ID)) {
                names.append(account.originalName);
            }
            return names;
        };
        QTRY_COMPARE(remembered(), QStringList("GitHub:user"));

        deleteAccount("GitHub:user");

        QTRY_COMPARE(remembered(), QStringList());
        QVERIFY(!hasAccount("GitHub:user"));

        call(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false});

        QTRY_COMPARE(remembered(), QStringList("new"));
        QTRY_VERIFY(hasAccount("new"));
    }

    /// Another program can have changed the accounts while the key was away
    void testRemembersAccountsUntilKeyIsRead()
    {
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        connectKey();
        unplugKey();
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);  // no accounts any more
        HeldAnswers accounts(QByteArray::fromHex("00a40001"));  // CALCULATE ALL

        plugInKey();

        QTRY_COMPARE(accounts.count(), 1);
        QVERIFY(hasAccount("GitHub:user"));
        accounts.release();
        QTRY_VERIFY(!hasAccount("GitHub:user"));
    }

    void testKeyKeepsItsName_data()
    {
        QTest::addColumn<QString>("ownName");
        QTest::newRow("own name") << QStringLiteral("Work");
        QTest::newRow("name that the daemon has chosen") << QString();
    }

    void testKeyKeepsItsName()
    {
        QFETCH(const QString, ownName);
        connectKey();
        if (!ownName.isEmpty()) {
            call(DEVICE_PATH, PROPERTIES, "Set", {DEVICE, "Name", QVariant::fromValue(QDBusVariant(ownName))});
            QTRY_COMPARE(property(DEVICE, "Name").toString(), ownName);
        }
        const QString name = property(DEVICE, "Name").toString();
        QVERIFY(!name.isEmpty());

        unplugKey();
        connectKey();
        stopDaemon();
        startDaemon();
        QTRY_VERIFY(isReady());

        QCOMPARE(property(DEVICE, "Name").toString(), name);
    }

    /// The key counts these codes itself, so none of them may get lost or be copied twice
    void testCopiesHotpCodes()
    {
        connectKey({{.name = "GitHub:user", .type = OathType::HOTP}});

        for (const QString &code : {QStringLiteral("755224"), QStringLiteral("287082")}) {  // RFC 4226, appendix D
            choose("GitHub:user", "copy");
            QTRY_COMPARE(QApplication::clipboard()->text(), code);
        }
    }

    void testKeepsKeysApart()
    {
        connectKey({{.name = "GitHub:user"}});
        const QString otherId = QStringLiteral("fedcba0987654321");
        const auto other = std::make_shared<VirtualYubiKey>(otherId);
        other->addAccount({.name = "GitHub:user", .type = OathType::HOTP});
        VirtualPcsc::plugIn(QStringLiteral("Another reader"), other);
        QTRY_VERIFY(hasAccount("GitHub:user", otherId));

        choose("GitHub:user", "copy", otherId);
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("755224"));  // RFC 4226, appendix D
        QCOMPARE(m_key->commands(0xA2).size(), 0);

        unplugKey();
        choose("GitHub:user", "copy", otherId);
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("287082"));
    }

    /// People send logs around when something does not work
    void testLogsNoSecrets()
    {
        stopDaemon();
        const LogCapture log;
        startDaemon();
        connectKey({{.name = "GitHub:user", .type = OathType::HOTP}});

        choose("GitHub:user", "copy");
        QTRY_VERIFY(!m_notifications->texts().filter(QStringLiteral("755224")).isEmpty());
        choose("GitHub:user", "type");  // copies the code, because it cannot type it here
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("287082"));
        call(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false});
        QTRY_VERIFY(hasAccount("new"));

        QVERIFY(!log.messages().isEmpty());
        for (const char *secret : {"755224", "287082", "JBSWY3DPEHPK3PXP"}) {
            QCOMPARE(log.messagesWith(QString::fromLatin1(secret)), QStringList());
        }
        static const QRegularExpression lengthOfSecret(QStringLiteral("(secret|Clipboard|Typing|typeText|Sen[dt]).*\\d+( char|$)"
                                                                      "|(secret|Clipboard|Text).*length"));
        QCOMPARE(log.messagesWith(lengthOfSecret), QStringList());
    }

    void testCopiesCodesAfterOtherApplicationsUsedKey_data()
    {
        QTest::addColumn<VirtualPcsc::Reset>("reset");
        QTest::newRow("reset") << VirtualPcsc::Reset::Warm;
        QTest::newRow("power cut") << VirtualPcsc::Reset::PowerCut;
        QTest::newRow("power lost") << VirtualPcsc::Reset::PowerLost;
    }

    /// Applications may reset a card when they are done with it. The key counts these codes, so each one is a new one.
    void testCopiesCodesAfterOtherApplicationsUsedKey()
    {
        QFETCH(const VirtualPcsc::Reset, reset);
        connectKey({{.name = "GitHub:user", .type = OathType::HOTP}});

        for (const QString &code : {QStringLiteral("755224"), QStringLiteral("287082")}) {  // RFC 4226, appendix D
            VirtualPcsc::resetCard(READER, reset);
            choose("GitHub:user", "copy");
            QTRY_COMPARE(QApplication::clipboard()->text(), code);
        }
    }

    /// After a change of the accounts, the daemon uses the codes that it has got from the key along with their list
    void testCopiesCodeForOtherPeriod()
    {
        const QByteArray name = QByteArray::number(LONG_PERIOD) + "/GitHub:user";
        connectKey({{.name = name}, {.name = "old"}});
        deleteAccount("old");
        QTRY_VERIFY(!hasAccount("old"));

        choose(name, "copy");

        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("287082"));  // RFC 4226, appendix D: count 1
    }

    void testCopiesCodeOfNewSecret_data()
    {
        QTest::addColumn<bool>("deletesOldAccount");
        QTest::newRow("deleted and added again") << true;
        QTest::newRow("overwritten") << false;
    }

    /// Services let their users set up two-factor authentication anew, usually with the same account name
    void testCopiesCodeOfNewSecret()
    {
        QFETCH(const bool, deletesOldAccount);
        const QByteArray name = QByteArray::number(LONG_PERIOD) + "/GitHub:user";
        connectKey({{.name = name}});
        choose(name, "copy");
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("287082"));  // RFC 4226, appendix D: count 1
        if (deletesOldAccount) {
            deleteAccount(name);
            QTRY_VERIFY(!hasAccount(name));
        }

        const QDBusPendingCall added =
            call(DEVICE_PATH, DEVICE, "AddCredential", {"GitHub:user", "JBSWY3DPEHPK3PXP", "", "", 0, LONG_PERIOD, 0, false});
        QTRY_VERIFY(added.isFinished());
        QTRY_VERIFY(hasAccount(name));
        choose(name, "copy");

        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("996554"));
    }

    void testTellsThatKeyWasNotTouched_data()
    {
        QTest::addColumn<QString>("reader");
        QTest::addColumn<std::shared_ptr<VirtualOathDevice>>("key");
        QTest::addColumn<QString>("keyId");
        QTest::newRow("YubiKey") << READER << std::shared_ptr<VirtualOathDevice>(std::make_shared<VirtualYubiKey>(KEY_ID)) << KEY_ID;
        QTest::newRow("Nitrokey") << NITROKEY_READER << std::shared_ptr<VirtualOathDevice>(std::make_shared<VirtualNitrokey>(KEY_ID))
                                  << NITROKEY_ID;
    }

    void testTellsThatKeyWasNotTouched()
    {
        QFETCH(const QString, reader);
        QFETCH(const std::shared_ptr<VirtualOathDevice>, key);
        key->addAccount({.name = "GitHub:user", .touch = true});
        key->setTouch([] { return false; });
        VirtualPcsc::plugIn(reader, key);
        QFETCH(const QString, keyId);
        QTRY_VERIFY(hasAccount("GitHub:user", keyId));

        QCOMPARE(outcome(calculateCode("GitHub:user", keyId)), "TouchTimeout");
    }

    void testTellsWhyThereIsNoCode_data()
    {
        QTest::addColumn<QString>("password");
        QTest::addColumn<std::function<void(VirtualYubiKey &)>>("otherProgram");
        QTest::addColumn<QString>("reason");
        const std::function<void(VirtualYubiKey &)> setPassword = [](VirtualYubiKey &key) { key.setPassword("other"); };
        const std::function<void(VirtualYubiKey &)> deleteAccount = [](VirtualYubiKey &key) {
            key.processApdu(QByteArray::fromHex("00a4040007a0000005272101"));
            key.processApdu(QByteArray::fromHex("000200000d710b") + "GitHub:user");
            QVERIFY(!key.account("GitHub:user"));
        };
        QTest::newRow("password set") << QString() << setPassword << QStringLiteral("PasswordRequired");
        QTest::newRow("password changed") << QStringLiteral("password") << setPassword << QStringLiteral("WrongPassword");
        QTest::newRow("account deleted") << QString() << deleteAccount << QStringLiteral("NoSuchCredential");
    }

    void testTellsWhyThereIsNoCode()
    {
        QFETCH(const QString, password);
        QFETCH(const std::function<void(VirtualYubiKey &)>, otherProgram);
        connectKey({{.name = "GitHub:user"}}, password);

        otherProgram(*m_key);

        QTEST(outcome(calculateCode("GitHub:user")), "reason");
    }

    /// A key can wait for a touch much longer than a code is valid
    void testCodeIsAsOldAsTheQuestion()
    {
        const QByteArray name = "2/GitHub:user";
        connectKey({{.name = name, .touch = true}});
        m_key->setTouch([] {
            QThread::msleep(2500);
            return true;
        });

        const OathResult<GenerateCodeResult> code = calculateCode(name);

        QVERIFY(code.has_value());
        const qint64 step = qFromBigEndian<qint64>(m_key->commands(0xA2).constLast().last(8).constData());
        QCOMPARE(code->validUntil, (step + 1) * 2);
    }

private:
    /// Without the question whether the user is sure
    void deleteAccount(const QByteArray &name) const
    {
        const auto deleted = service()->getCredentialService()->deleteCredential(KEY_ID, QString::fromUtf8(name));
        QTRY_VERIFY(deleted.isFinished());
        QCOMPARE(outcome(deleted.result()), "success");
    }

    static bool hasOpenWindow() { return std::ranges::any_of(QApplication::topLevelWidgets(), &QWidget::isVisible); }
};

QTEST_MAIN(TestOathDBusService)
#include "test_oath_dbus_service.moc"
