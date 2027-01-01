/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusVariant>
#include <QDeadlineTimer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QThread>
#include <QWidget>
#include <QtEndian>

#include <algorithm>
#include <functional>
#include <memory>
#include <thread>

#include "daemon/dbus/oath_credential_object.h"
#include "daemon/oath/oath_device.h"
#include "daemon/oath_error.h"
#include "daemon/services/credential_service.h"
#include "daemon/services/oath_service.h"
#include "daemon/storage/oath_database.h"
#include "daemon/ui/error_text.h"
#include "helpers/daemon_test.h"
#include "helpers/log_capture.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString CREDENTIAL_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/devices/dev_1234567890abcdef/credentials/github_colon_user");

/// This time step began in 2017 and ends in 2065, so a code stays the same during a test: the one for count 1
constexpr int LONG_PERIOD = 1500000000;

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
        QTest::newRow("copy code") << message(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {});
        QTest::newRow("delete credential") << message(CREDENTIAL_PATH, CREDENTIAL, "Delete", {});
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
        call(CREDENTIAL_PATH, CREDENTIAL, "GenerateCode", {});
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

    /// Different every time, so it can only show that something is wrong
    void testSurvivesUnpluggingDuringRequests()
    {
        connectKey({{.name = "GitHub:user"}, {.name = "GitLab:user", .type = OathType::HOTP}});
        VirtualPcsc::setCommandHook([] { QThread::msleep(5); });
        const QList<QDBusMessage> requests = {
            message(CREDENTIAL_PATH, CREDENTIAL, "GenerateCode", {}),
            message(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {}),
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
        const auto requestCode = [] { return call(credentialPath(QStringLiteral("GitLab:user")), CREDENTIAL, "GenerateCode", {}); };
        QDBusPendingCall request = requestCode();
        const auto hasCalculatedCode = [&] {
            if (request.isFinished()) {
                request = requestCode();
            }
            return m_key->account("GitLab:user")->counter > 0;
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasCalculatedCode(), 10000);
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

        const QDBusPendingCall reply = call(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {});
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
        QVERIFY(hasObject("GitHub:user"));

        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(false); });

        QTRY_VERIFY(!hasObject("GitHub:user"));
    }

    void testRemembersAccountsOfPluggedInKeyWhenCacheIsSwitchedOn()
    {
        connectKey();

        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });

        unplugKey();
        QTest::qWait(50);  // in which nothing must disappear
        QVERIFY(hasObject("GitHub:user"));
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

        call(CREDENTIAL_PATH, CREDENTIAL, "Delete", {});

        QTRY_VERIFY(!hasObject("GitHub:user"));
        QCOMPARE(remembered(), QStringList());

        call(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false});

        QTRY_COMPARE(remembered(), QStringList("new"));
        QTRY_VERIFY(hasObject("new"));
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
            call(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {});
            QTRY_COMPARE(QApplication::clipboard()->text(), code);
        }
    }

    /// People send logs around when something does not work
    void testKeepsKeysApart()
    {
        connectKey({{.name = "GitHub:user"}});
        const auto other = std::make_shared<VirtualYubiKey>(QStringLiteral("fedcba0987654321"));
        other->addAccount({.name = "GitHub:user", .type = OathType::HOTP});
        VirtualPcsc::plugIn(QStringLiteral("Another reader"), other);
        const QString otherAccount = QStringLiteral("/pl/jkolo/yubikey/oath/devices/dev_fedcba0987654321/credentials/github_colon_user");
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(otherAccount));

        call(otherAccount, CREDENTIAL, "CopyToClipboard", {});
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("755224"));  // RFC 4226, appendix D
        QCOMPARE(m_key->commands(0xA2).size(), 0);

        unplugKey();
        call(otherAccount, CREDENTIAL, "CopyToClipboard", {});
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("287082"));
    }

    void testLogsNoSecrets()
    {
        stopDaemon();
        const LogCapture log;
        startDaemon();
        connectKey({{.name = "GitHub:user", .type = OathType::HOTP}});

        call(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {});
        QTRY_VERIFY(!m_notifications->texts().filter(QStringLiteral("755224")).isEmpty());
        call(CREDENTIAL_PATH, CREDENTIAL, "TypeCode", {true});  // copies the code, because it cannot type it here
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("287082"));
        call(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false});
        QTRY_VERIFY(hasObject(QStringLiteral("new")));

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
            call(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {});
            QTRY_COMPARE(QApplication::clipboard()->text(), code);
        }
    }

    /// After a change of the accounts, the daemon uses the codes that it has got from the key along with their list
    void testCopiesCodeForOtherPeriod()
    {
        const QString name = QStringLiteral("%1/GitHub:user").arg(LONG_PERIOD);
        connectKey({{.name = name.toUtf8()}, {.name = "old"}});
        call(credentialPath(QStringLiteral("old")), CREDENTIAL, "Delete", {});
        QTRY_VERIFY(!hasObject(QStringLiteral("old")));

        call(credentialPath(name), CREDENTIAL, "CopyToClipboard", {});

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
        const QString name = QStringLiteral("%1/GitHub:user").arg(LONG_PERIOD);
        connectKey({{.name = name.toUtf8()}});
        call(credentialPath(name), CREDENTIAL, "CopyToClipboard", {});
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("287082"));  // RFC 4226, appendix D: count 1
        if (deletesOldAccount) {
            call(credentialPath(name), CREDENTIAL, "Delete", {});
            QTRY_VERIFY(!hasObject(name));
        }

        const QDBusPendingCall added =
            call(DEVICE_PATH, DEVICE, "AddCredential", {"GitHub:user", "JBSWY3DPEHPK3PXP", "", "", 0, LONG_PERIOD, 0, false});
        QTRY_VERIFY(added.isFinished());
        QTRY_VERIFY(hasObject(name));
        call(credentialPath(name), CREDENTIAL, "CopyToClipboard", {});

        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("996554"));
    }

    void testUsesCodeAgainWhileItIsValid_data()
    {
        QTest::addColumn<int>("period");
        QTest::addColumn<int>("calculations");
        QTest::newRow("too short to type it") << 10 << 2;
        QTest::newRow("long enough") << LONG_PERIOD << 1;
    }

    /// KRunner asks for the same codes after every letter
    void testUsesCodeAgainWhileItIsValid()
    {
        QFETCH(const int, period);
        const QString name = QStringLiteral("%1/GitHub:user").arg(period);
        connectKey({{.name = name.toUtf8()}});
        const QSignalSpy generated(account(name), &OathCredentialObject::CodeGenerated);

        for (int i = 1; i <= 2; ++i) {
            call(credentialPath(name), CREDENTIAL, "GenerateCode", {});
            QTRY_COMPARE(generated.count(), i);
        }

        QTEST(static_cast<int>(m_key->commands(0xA2).size()), "calculations");
    }

    void testTellsThatKeyWasNotTouched_data()
    {
        QTest::addColumn<QString>("reader");
        QTest::addColumn<std::shared_ptr<VirtualOathDevice>>("key");
        QTest::addColumn<QString>("path");
        QTest::newRow("YubiKey") << READER << std::shared_ptr<VirtualOathDevice>(std::make_shared<VirtualYubiKey>(KEY_ID)) << DEVICE_PATH;
        QTest::newRow("Nitrokey") << NITROKEY_READER << std::shared_ptr<VirtualOathDevice>(std::make_shared<VirtualNitrokey>(KEY_ID))
                                  << NITROKEY_PATH;
    }

    void testTellsThatKeyWasNotTouched()
    {
        QFETCH(const QString, reader);
        QFETCH(const std::shared_ptr<VirtualOathDevice>, key);
        QFETCH(const QString, path);
        key->addAccount({.name = "GitHub:user", .touch = true});
        key->setTouch([] { return false; });
        VirtualPcsc::plugIn(reader, key);
        const QString account = path + QStringLiteral("/credentials/github_colon_user");
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(account));

        QCOMPARE(reasonForNoCode(account), errorText({OathError::Kind::TouchTimeout}));
    }

    void testTellsWhyThereIsNoCode_data()
    {
        QTest::addColumn<QString>("password");
        QTest::addColumn<std::function<void(VirtualYubiKey &)>>("otherProgram");
        QTest::addColumn<OathError>("reason");
        const std::function<void(VirtualYubiKey &)> setPassword = [](VirtualYubiKey &key) { key.setPassword("other"); };
        const std::function<void(VirtualYubiKey &)> deleteAccount = [](VirtualYubiKey &key) {
            key.processApdu(QByteArray::fromHex("00a4040007a0000005272101"));
            key.processApdu(QByteArray::fromHex("000200000d710b") + "GitHub:user");
            QVERIFY(!key.account("GitHub:user"));
        };
        QTest::newRow("password set") << QString() << setPassword << OathError{OathError::Kind::PasswordRequired};
        QTest::newRow("password changed") << QStringLiteral("password") << setPassword << OathError{OathError::Kind::WrongPassword};
        QTest::newRow("account deleted") << QString() << deleteAccount << OathError{OathError::Kind::NoSuchCredential};
    }

    void testTellsWhyThereIsNoCode()
    {
        QFETCH(const QString, password);
        QFETCH(const std::function<void(VirtualYubiKey &)>, otherProgram);
        QFETCH(const OathError, reason);
        connectKey({{.name = "GitHub:user"}}, password);

        otherProgram(*m_key);

        QCOMPARE(reasonForNoCode(CREDENTIAL_PATH), errorText(reason));
    }

    /// A key can wait for a touch much longer than a code is valid
    void testCodeIsAsOldAsTheQuestion()
    {
        const QString name = QStringLiteral("2/GitHub:user");
        connectKey({{.name = name.toUtf8(), .touch = true}});
        m_key->setTouch([] {
            QThread::msleep(2500);
            return true;
        });
        const QSignalSpy generated(account(name), &OathCredentialObject::CodeGenerated);

        call(credentialPath(name), CREDENTIAL, "GenerateCode", {});

        QTRY_COMPARE(generated.count(), 1);
        const qint64 step = qFromBigEndian<qint64>(m_key->commands(0xA2).constLast().last(8).constData());
        QCOMPARE(generated.first().at(1).toLongLong(), (step + 1) * 2);
    }

private:
    static OathCredentialObject *account(const QString &name)
    {
        return qobject_cast<OathCredentialObject *>(QDBusConnection::sessionBus().objectRegisteredAt(credentialPath(name)));
    }

    /// @return What clients read when they ask for a code
    static QString reasonForNoCode(const QString &path)
    {
        const auto *const account = qobject_cast<OathCredentialObject *>(QDBusConnection::sessionBus().objectRegisteredAt(path));
        QSignalSpy codes(account, &OathCredentialObject::CodeGenerated);
        call(path, CREDENTIAL, "GenerateCode", {});
        return codes.wait() && codes.first().at(0).toString().isEmpty() ? codes.first().at(2).toString() : QString();
    }

    static bool hasOpenWindow() { return std::ranges::any_of(QApplication::topLevelWidgets(), &QWidget::isVisible); }
};

QTEST_MAIN(TestOathDBusService)
#include "test_oath_dbus_service.moc"
