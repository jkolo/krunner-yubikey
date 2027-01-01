/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QClipboard>
#include <QDBusPendingReply>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QScopeGuard>
#include <QTest>

#include <memory>

#include "daemon/infrastructure/pcsc_worker_pool.h"
#include "daemon/oath/oath_device_manager.h"
#include "daemon/runner/runner_service.h"
#include "fakes/fake_portal.h"
#include "helpers/daemon_test.h"
#include "mocks/fake_window_system.h"
#include "mocks/other_card.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

// The code of such an account stays the same until 2065. It is the one of RFC 4226 for the count 1.
const VirtualAccount BANK{.name = "1500000000/Bank:user"};
const QString BANK_CODE = QStringLiteral("287082");
const VirtualAccount OTHER_BANK{.name = "1500000000/Bank:other", .secret = "another secret 12345"};
const QString OTHER_BANK_CODE = QStringLiteral("913430");
const VirtualAccount WITH_TOUCH{.name = "1500000000/Safe:user", .touch = true};
const VirtualAccount COUNTED{.name = "Mail:user", .type = OathType::HOTP};

constexpr quint8 CALCULATE = 0xA2;
constexpr quint8 SELECT = 0xA4;
const QByteArray CALCULATE_COMMAND = QByteArray::fromHex("00a2");
const QByteArray CALCULATE_ALL_COMMAND = QByteArray::fromHex("00a40001");
const QByteArray SELECT_COMMAND = QByteArray::fromHex("00a404");

QStringList texts(const RunnerMatches &matches)
{
    QStringList texts;
    for (const RunnerMatch &match : matches) {
        texts << match.text;
    }
    return texts;
}

QStringList *loggedMessages = nullptr;

} // namespace

/// What the daemon answers when KRunner calls it
class TestRunnerService : public DaemonTest
{
    Q_OBJECT

    static QDBusPendingCall search(const QString &query) { return callRunner("Match", {query}); }
    /// @return What the user sees for it
    static QStringList found(const QString &query)
    {
        const QDBusPendingReply<RunnerMatches> reply = search(query);
        return QTest::qWaitFor([&reply] { return reply.isFinished(); }) && reply.isValid() ? texts(reply.value())
                                                                                           : QStringList(reply.error().message());
    }

    static void showCodes()
    {
        changeSettings([](OathSettings &settings) { settings.setShowCode(true); });
    }

protected Q_SLOTS:
    void initTestCase()
    {
        DaemonTest::initTestCase();
        m_portal = m_session.offer<FakePortal>();
        QVERIFY(m_portal);
    }

    void init()
    {
        m_portal->clear();
        FakeWindowSystem::clear();
        DaemonTest::init();
    }

private Q_SLOTS:
    void testTellsAboutItself()
    {
        const QDBusPendingReply<QVariantMap> config = callRunner("Config");
        const QDBusPendingReply<RunnerActions> actions = callRunner("Actions");
        QTRY_VERIFY(config.isFinished() && actions.isFinished());

        QCOMPARE(config.value(), (QVariantMap{{"MinLetterCount", 2}}));
        QStringList ids;
        for (const RunnerButton &button : actions.value()) {
            QVERIFY(!button.text.isEmpty());
            QVERIFY(!button.iconName.isEmpty());
            ids << button.id;
        }
        QCOMPARE(ids, QStringList({"copy", "type", "delete"}));
    }

    void testFindsAccounts()
    {
        connectKey({BANK, WITH_TOUCH, COUNTED});

        QCOMPARE(found("user"), QStringList({"Bank (user)", "Safe (user)", "Mail (user)"}));
        QCOMPARE(found("ban"), QStringList("Bank (user)"));
        QCOMPARE(found("nothing"), QStringList());
        QCOMPARE(m_key->commands(CALCULATE).size(), 0);
    }

    void testFindsAccountsOfMissingKey_data()
    {
        QTest::addColumn<bool>("isRemembered");

        QTest::newRow("remembered") << true;
        QTest::newRow("not remembered") << false;
    }

    void testFindsAccountsOfMissingKey()
    {
        QFETCH(bool, isRemembered);
        changeSettings([isRemembered](OathSettings &settings) { settings.setEnableCredentialsCache(isRemembered); });
        connectKey({BANK});
        unplugKey();

        QCOMPARE(found("ban"), isRemembered ? QStringList("Bank (user)") : QStringList());
        QCOMPARE(found("totp").size(), 1);  // A new account can wait for the key
    }

    void testAsksForPassword()
    {
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->setPassword("secret");
        plugInKey();

        QTRY_COMPARE(found("anything").size(), 1);
        QVERIFY(found("anything").first().startsWith("YubiKey password required"));
    }

    void testShowsCodes()
    {
        connectKey({BANK, WITH_TOUCH, COUNTED});
        showCodes();

        QCOMPARE(found("user"), QStringList({"Bank (user) - " + BANK_CODE, "Safe (user) 👆", "Mail (user)"}));
        QCOMPARE(m_key->account(COUNTED.name)->counter, 0U);
    }

    /// Each letter is a new search
    void testAsksKeyOnlyOnceForCode()
    {
        connectKey({BANK, OTHER_BANK});
        showCodes();

        for (const QString query : {"ba", "ban", "bank", "ban", "bank"}) {
            QCOMPARE(found(query), QStringList({"Bank (user) - " + BANK_CODE, "Bank (other) - " + OTHER_BANK_CODE}));
        }

        QCOMPARE(m_key->commands(CALCULATE).size(), 2);
    }

    /// It does not help either to ask again shortly before the code expires
    void testAsksKeyOnlyOnceForShortCode()
    {
        connectKey({{.name = "10/Bank:user"}});
        showCodes();

        for (const QString query : {"ba", "ban", "bank", "ban", "bank"}) {
            QCOMPARE(found(query).size(), 1);
        }

        QVERIFY(m_key->commands(CALCULATE).size() <= 2);  // 2 if the next period has begun in the meantime
    }

    void testAsksKeyAgainWhenCodeHasExpired()
    {
        connectKey({{.name = "2/Bank:user"}});
        showCodes();
        const QStringList first = found("ban");

        QTRY_VERIFY(found("ban") != first);

        QVERIFY(m_key->commands(CALCULATE).size() >= 2);
    }

    void testCalculatesOnlyWhatItShows()
    {
        connectKey({BANK, {.name = "GitHub:user"}});
        showCodes();

        QCOMPARE(found("ban"), QStringList("Bank (user) - " + BANK_CODE));

        QCOMPARE(m_key->commands(CALCULATE).size(), 1);
    }

    void testDoesNotWaitLongForCodes()
    {
        connectKey({BANK, OTHER_BANK});
        showCodes();
        HeldAnswers answers(CALCULATE_COMMAND);

        QElapsedTimer timer;
        timer.start();
        const QDBusPendingReply<RunnerMatches> reply = search("ban");
        QTRY_COMPARE(answers.count(), 1);
        answers.release(1);

        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(timer.elapsed() >= 900 && timer.elapsed() < 2000, qPrintable(QString::number(timer.elapsed())));
        const QStringList shown = texts(reply.value());
        QCOMPARE(shown.size(), 2);
        QCOMPARE(shown.filter(" - ").size(), 1);  // One code came in time
    }

    void testNewSearchEndsLastOne_data()
    {
        QTest::addColumn<QString>("method");
        QTest::addColumn<QVariantList>("arguments");

        QTest::newRow("next letter") << "Match" << QVariantList{"bank"};
        QTest::newRow("KRunner is closed") << "Teardown" << QVariantList();
        QTest::newRow("user has chosen") << "Run" << QVariantList{QString("yubikey_" + KEY_ID + "_Mail:user"), "copy"};
    }

    void testNewSearchEndsLastOne()
    {
        QFETCH(QString, method);
        QFETCH(QVariantList, arguments);
        connectKey({BANK, COUNTED});
        showCodes();
        HeldAnswers answers(CALCULATE_COMMAND);
        const QDBusPendingReply<RunnerMatches> reply = search("ban");
        QTRY_COMPARE(answers.count(), 1);

        QElapsedTimer timer;
        timer.start();
        const QDBusPendingCall next = callRunner(method, arguments);

        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(reply.isValid(), qPrintable(reply.error().message()));
        QVERIFY(timer.elapsed() < 500);
    }

    /// Somebody may search in the application menu at the same time
    void testAnswersSeveralPrograms()
    {
        connectKey({BANK});
        showCodes();
        HeldAnswers answers(CALCULATE_COMMAND);
        const QDBusPendingReply<RunnerMatches> first = search("ban");
        QDBusConnection other = QDBusConnection::connectToBus(m_session.busAddress(), "other client");
        const QDBusPendingReply<RunnerMatches> second = other.asyncCall(message(RunnerService::PATH, "org.kde.krunner1", "Match", {"ban"}));
        QTRY_COMPARE(answers.count(), 1);
        QTest::qWait(100);

        answers.release();

        QTRY_VERIFY(first.isFinished() && second.isFinished());
        QCOMPARE(texts(first.value()), QStringList("Bank (user) - " + BANK_CODE));
        QCOMPARE(texts(second.value()), QStringList("Bank (user) - " + BANK_CODE));
        QCOMPARE(m_key->commands(CALCULATE).size(), 1);
    }

    /// What the user has chosen comes before what is only to be shown
    void testForgetsCodesToShowWhenUserHasChosen()
    {
        connectKey({BANK, OTHER_BANK, COUNTED});
        showCodes();
        HeldAnswers answers(CALCULATE_COMMAND);
        const QDBusPendingCall reply = search("ban");
        QTRY_COMPARE(answers.count(), 1);

        choose(COUNTED.name, "copy");
        QTest::qWait(100);
        answers.release();

        QTRY_COMPARE(QApplication::clipboard()->text(), "755224");
        QCOMPARE(m_key->commands(CALCULATE).size(), 2);
    }

    /// Every letter begins a new search, and each one wants the codes of all accounts
    void testBusyKeyDoesNotHoldUpOthers()
    {
        connectKey({{.name = "Shop:1"}, {.name = "Shop:2"}, {.name = "Shop:3"}, {.name = "Shop:4"}, {.name = "Shop:5"}});
        const auto nitrokey = std::make_shared<VirtualNitrokey>(KEY_ID);
        nitrokey->addAccount(BANK);
        VirtualPcsc::plugIn(NITROKEY_READER, nitrokey);
        QTRY_VERIFY(hasAccount(BANK.name, NITROKEY_ID));
        showCodes();
        HeldAnswers answers(CALCULATE_COMMAND);
        search("sh");
        QTRY_COMPARE(answers.count(), 1);
        answers.stop();
        for (const char *const query : {"sho", "shop", "shop:", "shop", "sho"}) {
            search(query);
        }

        choose(BANK.name, "copy", NITROKEY_ID);

        QTRY_COMPARE_WITH_TIMEOUT(QApplication::clipboard()->text(), BANK_CODE, 2000);
        const qsizetype commands = m_key->commands(SELECT).size();
        answers.release();
        PcscWorkerPool::instance().waitForDone();
        QCOMPARE(m_key->commands(SELECT).size(), commands);  // Nobody waits for these codes any more
    }

    /// Such a key would wait for a touch that nobody has asked for
    void testCalculatesNothingIfKeyDoesNotTellAboutTouch_data()
    {
        QTest::addColumn<Version>("application");
        QTest::addColumn<QString>("shown");

        QTest::newRow("tells it") << Version(4, 11, 0) << "Bank (user) - " + BANK_CODE;
        QTest::newRow("does not tell it") << Version(4, 10, 0) << "Bank (user)";
    }

    void testCalculatesNothingIfKeyDoesNotTellAboutTouch()
    {
        QFETCH(Version, application);
        const auto nitrokey = std::make_shared<VirtualNitrokey>(KEY_ID, application);
        nitrokey->addAccount(BANK);
        VirtualPcsc::plugIn(NITROKEY_READER, nitrokey);
        showCodes();

        QTRY_COMPARE(found("ban").size(), 1);
        QTEST(found("ban").first(), "shown");
    }

    void testWaitsForKeyThatIsBeingRead_data()
    {
        QTest::addColumn<QByteArray>("command");

        QTest::newRow("finds out what it is") << SELECT_COMMAND;
        QTest::newRow("lists its accounts") << CALCULATE_ALL_COMMAND;
    }

    /// The user may search at once after the key was plugged in
    void testWaitsForKeyThatIsBeingRead()
    {
        QFETCH(QByteArray, command);
        HeldAnswers answers(command);
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->addAccount(BANK);
        plugInKey();
        QTRY_COMPARE(answers.count(), 1);

        const QDBusPendingReply<RunnerMatches> reply = search("ban");
        QTest::qWait(200);
        QVERIFY(!reply.isFinished());
        answers.release();

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(texts(reply.value()), QStringList("Bank (user)"));
    }

    /// KRunner starts the daemon if it does not run, for example after an update
    void testFirstSearchWaitsForKeys()
    {
        connectKey({BANK});
        stopDaemon();
        startDaemon();

        QCOMPARE(found("ban"), QStringList("Bank (user)"));
    }

    /// pcscd can start together with the daemon, and it lists a reader before it knows whether there is a card in it
    void testFirstSearchWaitsForReader()
    {
        stopDaemon();
        VirtualPcsc::beginPlugIn(READER);
        startDaemon();
        const QDBusPendingReply<RunnerMatches> reply = search("ban");
        QTest::qWait(200);
        QVERIFY(!reply.isFinished());

        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->addAccount(BANK);
        plugInKey();

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(texts(reply.value()), QStringList("Bank (user)"));
    }

    void testFirstSearchDoesNotWaitForNothing_data()
    {
        QTest::addColumn<bool>("isServiceRunning");

        QTest::newRow("no reader") << true;
        QTest::newRow("no PC/SC service") << false;
    }

    void testFirstSearchDoesNotWaitForNothing()
    {
        QFETCH(bool, isServiceRunning);
        stopDaemon();
        VirtualPcsc::setServiceRunning(isServiceRunning);
        startDaemon();
        QElapsedTimer timer;
        timer.start();

        QCOMPARE(found("ban"), QStringList());

        QCOMPARE_LT(timer.elapsed(), 500);
    }

    /// On a reader without contacts, the user can put down one key right after the other
    void testWaitsForNextKey()
    {
        const QString firstKey = QStringLiteral("fedcba0987654321");
        HeldAnswers answers(CALCULATE_ALL_COMMAND);
        VirtualPcsc::placeCard(READER, std::make_shared<VirtualYubiKey>(firstKey));
        QTRY_COMPARE(answers.count(), 1);
        const QDBusPendingReply<RunnerMatches> reply = search("ban");
        QTest::qWait(100);
        QVERIFY(!reply.isFinished());
        answers.stop();
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->addAccount(BANK);

        VirtualPcsc::takeCard(READER);
        VirtualPcsc::placeCard(READER, m_key);
        QTRY_VERIFY(!tools().devices->getDevice(firstKey));
        answers.release();

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(texts(reply.value()), QStringList("Bank (user)"));
    }

    /// It is still plugged in
    void testWaitsForForgottenKey()
    {
        HeldAnswers answers(CALCULATE_ALL_COMMAND);
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->addAccount(BANK);
        plugInKey();
        QTRY_COMPARE(answers.count(), 1);
        const QDBusPendingReply<RunnerMatches> reply = search("ban");
        QTest::qWait(100);
        QVERIFY(!reply.isFinished());

        call(DEVICE_PATH, DEVICE, "Forget", {});
        answers.release();

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(texts(reply.value()), QStringList("Bank (user)"));
    }

    /// There are other cards than keys
    void testDoesNotWaitForOtherCard()
    {
        HeldAnswers answers(SELECT_COMMAND);
        VirtualPcsc::placeCard(READER, std::make_shared<OtherCard>());
        QTRY_COMPARE(answers.count(), 1);
        const QDBusPendingReply<RunnerMatches> reply = search("ban");
        QTest::qWait(100);
        QVERIFY(!reply.isFinished());
        QElapsedTimer timer;
        timer.start();

        answers.release();

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE_LT(timer.elapsed(), 500);
    }

    /// The names of the keys are in there, but the accounts come from the key itself
    void testFindsAccountsWithoutDatabase()
    {
        restartWithoutDatabase();
        connectKey({BANK});

        QCOMPARE(found("ban"), QStringList("Bank (user)"));
        QCOMPARE(found("totp").size(), 1);
        choose(BANK.name, "copy");
        QTRY_COMPARE(QApplication::clipboard()->text(), BANK_CODE);
    }

    void testDoesNotWaitLongForKey()
    {
        HeldAnswers answers(CALCULATE_ALL_COMMAND);
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        plugInKey();
        QTRY_COMPARE(answers.count(), 1);

        const QDBusPendingReply<RunnerMatches> reply = search("totp");

        QTRY_VERIFY_WITH_TIMEOUT(reply.isFinished(), 2000);
        QCOMPARE(reply.value().size(), 1);
    }

    void testCopiesAndTypes_data()
    {
        QTest::addColumn<OathSettings::EnumPrimaryAction::type>("primaryAction");
        QTest::addColumn<QString>("action");
        QTest::addColumn<bool>("isTyped");

        using Primary = OathSettings::EnumPrimaryAction;
        QTest::newRow("Enter copies") << Primary::Copy << "" << false;
        QTest::newRow("Enter types") << Primary::Type << "" << true;
        QTest::newRow("copy") << Primary::Type << "copy" << false;
        QTest::newRow("type") << Primary::Copy << "type" << true;
        QTest::newRow("unknown") << Primary::Copy << "something else" << false;
    }

    void testCopiesAndTypes()
    {
        QFETCH(OathSettings::EnumPrimaryAction::type, primaryAction);
        QFETCH(QString, action);
        QFETCH(bool, isTyped);
        changeSettings([primaryAction](OathSettings &settings) { settings.setPrimaryAction(primaryAction); });
        connectKey({BANK});

        choose(BANK.name, action);

        QTRY_COMPARE(isTyped ? m_portal->typed() : QApplication::clipboard()->text(), BANK_CODE);
        QCOMPARE(isTyped ? QApplication::clipboard()->text() : m_portal->typed(), QString());
    }

    void testWaitsForKeyThatWasUnplugged()
    {
        connectKey({BANK});
        unplugKey();

        choose(BANK.name, "copy");
        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().event, "reconnect");
        plugInKey();

        QTRY_COMPARE(QApplication::clipboard()->text(), BANK_CODE);
    }

    /// For example, if the user has just made the daemon forget the key
    void testTellsIfResultIsGone()
    {
        choose(BANK.name);

        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().event, "problem");
        QCOMPARE(m_notifications->open().first().text, "Device not found");
    }

    /// The token is for one window of the program that the user is working with
    void testTokenBelongsToOneProgram()
    {
        connectKey({BANK});
        QDBusConnection other = QDBusConnection::connectToBus(m_session.busAddress(), "other client");
        const QString id = QStringLiteral("yubikey_%1_").arg(KEY_ID) + BANK.name;

        callRunner("SetActivationToken", {"token"});
        QTest::qWait(50);
        other.asyncCall(message(RunnerService::PATH, "org.kde.krunner1", "Run", {QString("add-oath-to-dev_" + KEY_ID), ""}));
        QTRY_COMPARE(FakeWindowSystem::activations().size(), 1);
        callRunner("Run", {id, "delete"});
        QTRY_COMPARE(FakeWindowSystem::activations().size(), 2);
        callRunner("Run", {id, "delete"});
        QTRY_COMPARE(FakeWindowSystem::activations().size(), 3);

        const QList<FakeWindowSystem::Activation> expected{
            {"Add OATH Credential", {}},
            {"Delete Credential?", "token"},
            {"Delete Credential?", {}},
        };
        QCOMPARE(FakeWindowSystem::activations(), expected);
        QDBusConnection::disconnectFromBus("other client");
    }

    /// The user has chosen something else after all, or nothing
    void testForgetsTokenAfterSearch()
    {
        connectKey({BANK});

        callRunner("SetActivationToken", {"token"});
        callRunner("Teardown");
        choose(BANK.name, "delete");

        QTRY_COMPARE(FakeWindowSystem::activations().size(), 1);
        QCOMPARE(FakeWindowSystem::activations().first(), (FakeWindowSystem::Activation{"Delete Credential?", {}}));
    }

    void testLogsNothingPrivate()
    {
        QStringList messages;
        loggedMessages = &messages;
        QLoggingCategory::setFilterRules("pl.jkolo.yubikey.oath.*=true");
        const QtMessageHandler handler = qInstallMessageHandler([](QtMsgType, const QMessageLogContext &, const QString &message) {
            static QMutex mutex;
            const QMutexLocker locker(&mutex);
            *loggedMessages << message;
        });
        const auto restore = qScopeGuard([handler] {
            qInstallMessageHandler(handler);
            QLoggingCategory::setFilterRules({});
        });
        connectKey({BANK});
        showCodes();

        QCOMPARE(found("bank:us"), QStringList("Bank (user) - " + BANK_CODE));
        QCOMPARE(found("zażółć"), QStringList());
        choose(BANK.name, "copy");
        QTRY_COMPARE(QApplication::clipboard()->text(), BANK_CODE);
        callRunner("SetActivationToken", {"token-of-the-desktop"});
        QTest::qWait(100);

        QVERIFY(!messages.isEmpty());
        for (const QString &secret : {BANK_CODE, QString("bank:us"), QString("zażółć"), QString("token-of-the-desktop")}) {
            QCOMPARE(messages.filter(secret), QStringList());
        }
    }

private:
    FakePortal *m_portal = nullptr;
};

QTEST_MAIN(TestRunnerService)
#include "test_runner_service.moc"
