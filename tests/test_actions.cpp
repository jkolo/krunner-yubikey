/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KConfig>
#include <KConfigGroup>

#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusPendingCall>
#include <QDBusMessage>
#include <QDebug>
#include <QRegularExpression>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>

#include <winscard.h>

#include "daemon/dbus/oath_credential_object.h"
#include "daemon/oath/oath_device.h"
#include "daemon/oath_error.h"
#include "daemon/storage/oath_database.h"
#include "daemon/ui/error_text.h"
#include "daemon/utils/credential_id_encoder.h"
#include "helpers/daemon_test.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

// The codes are from RFC 4226, the first one for the count 0 and the other one for the count 1. The time step of the
// account with touch began in 2017 and ends in 2065.
const VirtualAccount PLAIN{.name = "GitHub:user", .type = OathType::HOTP};
const QString PLAIN_CODE = QStringLiteral("755224");
const VirtualAccount WITH_TOUCH{.name = "1500000000/Bank:user", .touch = true};
const QString CODE_WITH_TOUCH = QStringLiteral("287082");
const VirtualAccount OTHER_WITH_TOUCH{.name = "1500000000/Mail:user", .secret = "another secret 12345", .touch = true};
const QString OTHER_CODE_WITH_TOUCH = QStringLiteral("913430");  // calculated with Python

const QByteArray CALCULATE = QByteArray::fromHex("00a2");
const QString COPY = QStringLiteral("CopyToClipboard");
const QString TYPE = QStringLiteral("TypeCode");

/// The user, for whose touch a key waits
class Finger
{
public:
    explicit Finger(VirtualOathDevice &key)
    {
        key.setTouch([state = m_state] {
            state->waiting.release();
            state->answers.acquire();
            return !state->isAway;
        });
    }
    ~Finger() { m_state->answers.release(1000); }  // or else the daemon could not stop
    Q_DISABLE_COPY_MOVE(Finger)

    /// @return How often a key has begun to wait
    [[nodiscard]] int timesAwaited() const { return m_state->waiting.available(); }
    void touch()
    {
        m_state->isAway = false;
        m_state->answers.release();
    }
    /// The key gives up after about 15 seconds
    void stayAway()
    {
        m_state->isAway = true;
        m_state->answers.release();
    }

private:
    struct State {
        QSemaphore waiting;
        QSemaphore answers;
        std::atomic<bool> isAway = false;
    };
    std::shared_ptr<State> m_state = std::make_shared<State>();
};

} // namespace

/// What the user gets when they have chosen an account
class TestActions : public DaemonTest
{
    Q_OBJECT

private Q_SLOTS:
    void testCancelledActionDoesNothing_data() { addActions(); }

    void testCancelledActionDoesNothing()
    {
        QFETCH(const QString, action);
        connectKey({PLAIN, WITH_TOUCH});
        Finger finger(*m_key);
        act(action, WITH_TOUCH);
        QTRY_VERIFY(prompt());

        m_notifications->click("Cancel");

        QTRY_VERIFY(!prompt());
        finger.touch();
        waitForKey();
        QCOMPARE(QApplication::clipboard()->text(), QString());
        QCOMPARE(m_notifications->open().size(), 0);
    }

    void testWaitsForTouchOnlySoLong_data() { addActions(); }

    void testWaitsForTouchOnlySoLong()
    {
        QFETCH(const QString, action);
        changeSettings([](OathSettings &settings) { settings.setTouchTimeout(1); });
        connectKey({PLAIN, WITH_TOUCH});
        Finger finger(*m_key);

        act(action, WITH_TOUCH);

        QTRY_VERIFY(prompt());
        QTRY_VERIFY(!prompt());
        QTRY_COMPARE(shownTexts(), QStringList{errorText({.kind = OathError::Kind::TouchTimeout})});
        finger.touch();
        waitForKey();
        QCOMPARE(QApplication::clipboard()->text(), QString());
    }

    void testAsksKeyAgainThatHasGivenUp_data()
    {
        QTest::addColumn<OathType>("type");
        QTest::addColumn<QString>("code");
        QTest::newRow("code for a time") << OathType::TOTP << CODE_WITH_TOUCH;
        QTest::newRow("code that is counted") << OathType::HOTP << PLAIN_CODE;
    }

    /// A key waits for about 15 seconds, and the user may have chosen to wait longer
    void testAsksKeyAgainThatHasGivenUp()
    {
        QFETCH(const OathType, type);
        QFETCH(const QString, code);
        changeSettings([](OathSettings &settings) { settings.setTouchTimeout(20); });
        const VirtualAccount account{.name = WITH_TOUCH.name, .type = type, .touch = true};
        connectKey({account});
        Finger finger(*m_key);
        act(COPY, account);
        QTRY_VERIFY(prompt());
        QTest::qWait(1500);

        finger.stayAway();

        QTRY_COMPARE(finger.timesAwaited(), 2);
        QTest::qWait(1500);
        QVERIFY(prompt());
        finger.touch();
        QTRY_COMPARE(QApplication::clipboard()->text(), code);
        QTRY_VERIFY(!prompt());

        // For the user, it was one countdown
        QList<int> seconds;
        for (const QString &text : m_notifications->texts()) {
            static const QRegularExpression pattern(QStringLiteral("Timeout in (\\d+)s"));
            if (const QRegularExpressionMatch match = pattern.match(text); match.hasMatch()) {
                seconds.append(match.captured(1).toInt());
            }
        }
        QVERIFY(seconds.size() >= 3);
        QVERIFY2(std::ranges::is_sorted(seconds, std::ranges::greater()), qPrintable(QDebug::toString(seconds)));
    }

    /// Otherwise the key would go on blinking for a long time after the user was told that it was too late
    void testDoesNotAskKeyAgainShortlyBeforeEnd()
    {
        changeSettings([](OathSettings &settings) { settings.setTouchTimeout(4); });
        connectKey({PLAIN, WITH_TOUCH});
        Finger finger(*m_key);
        act(COPY, WITH_TOUCH);
        QTRY_VERIFY(prompt());
        QTest::qWait(1500);

        finger.stayAway();

        QTRY_COMPARE(shownTexts(), QStringList{errorText({.kind = OathError::Kind::TouchTimeout})});
        waitForKey();
        QCOMPARE(finger.timesAwaited(), 1);
    }

    void testWaitsForTouchWithoutLimit()
    {
        changeSettings([](OathSettings &settings) { settings.setTouchTimeout(0); });
        connectKey({WITH_TOUCH});
        Finger finger(*m_key);
        act(COPY, WITH_TOUCH);
        QTRY_VERIFY(prompt());

        QTest::qWait(1500);

        QVERIFY(prompt());
        finger.touch();
        QTRY_COMPARE(QApplication::clipboard()->text(), CODE_WITH_TOUCH);
        QTRY_VERIFY(!prompt());
    }

    /// The limits also apply if there is nothing to see
    void testWaitsForTouchOnlySoLongWithoutNotifications()
    {
        changeSettings([](OathSettings &settings) {
            settings.setShowNotifications(false);
            settings.setTouchTimeout(1);
        });
        connectKey({PLAIN, WITH_TOUCH});
        Finger finger(*m_key);
        act(COPY, WITH_TOUCH);
        QTRY_COMPARE(finger.timesAwaited(), 1);

        QTest::qWait(1500);
        finger.touch();

        waitForKey();
        QCOMPARE(QApplication::clipboard()->text(), QString());
        QCOMPARE(m_notifications->texts(), QStringList());
    }

    /// The key still blinks after the user has cancelled
    void testOneTouchIsEnoughAfterCancelling()
    {
        connectKey({WITH_TOUCH});
        Finger finger(*m_key);
        act(COPY, WITH_TOUCH);
        QTRY_VERIFY(prompt());
        m_notifications->click("Cancel");
        QTRY_VERIFY(!prompt());

        act(COPY, WITH_TOUCH);

        QTRY_VERIFY(prompt());
        finger.touch();
        QTRY_COMPARE(QApplication::clipboard()->text(), CODE_WITH_TOUCH);
        QCOMPARE(m_key->commands(0xA2).size(), 1);
    }

    /// A YubiKey does not tell that such an account requires a touch, it only takes longer to answer
    void testAsksForTouchOfAccountThatCounts()
    {
        connectKey({{.name = PLAIN.name, .type = OathType::HOTP, .touch = true}});
        Finger finger(*m_key);

        act(COPY, PLAIN);

        QTRY_VERIFY(prompt());
        finger.touch();
        QTRY_COMPARE(QApplication::clipboard()->text(), PLAIN_CODE);
        QTRY_VERIFY(!prompt());
    }

    void testNewActionReplacesLastOne()
    {
        connectKey({WITH_TOUCH, OTHER_WITH_TOUCH});
        Finger finger(*m_key);
        act(COPY, WITH_TOUCH);
        QTRY_COMPARE(finger.timesAwaited(), 1);

        const QDBusPendingCall reply = act(COPY, OTHER_WITH_TOUCH);
        QTRY_VERIFY(reply.isFinished());
        finger.touch();
        QTRY_COMPARE(finger.timesAwaited(), 2);
        QTRY_VERIFY(prompt());
        QCOMPARE(QApplication::clipboard()->text(), QString());
        finger.touch();

        QTRY_COMPARE(QApplication::clipboard()->text(), OTHER_CODE_WITH_TOUCH);
    }

    void testPromptNamesKey()
    {
        const auto key = std::make_shared<VirtualNitrokey>(KEY_ID);
        key->addAccount(WITH_TOUCH);
        const Finger finger(*key);
        VirtualPcsc::plugIn(NITROKEY_READER, key);
        const QString path = NITROKEY_PATH + "/credentials/" + CredentialIdEncoder::encode(QString::fromUtf8(WITH_TOUCH.name));
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));

        call(path, CREDENTIAL, COPY, {});

        QTRY_VERIFY(prompt());
        QVERIFY2(prompt()->title.contains("Nitrokey 3 - 562721119"), qPrintable(prompt()->title));
    }

    /// Without the portal of the desktop, nobody can type
    void testCopiesCodeThatCannotBeTyped()
    {
        connectKey({PLAIN});

        act(TYPE, PLAIN);

        QTRY_COMPARE(QApplication::clipboard()->text(), PLAIN_CODE);
        QTRY_COMPARE(shownTexts().size(), 1);
        QVERIFY2(shownTexts().first().contains("The code is in the clipboard instead"), qPrintable(shownTexts().first()));
        QCOMPARE(m_key->commands(0xA2).size(), 1);
    }

    void testTellsWhyThereIsNoCode_data()
    {
        QTest::addColumn<QString>("action");
        QTest::addColumn<OathError>("reason");
        for (const QString &action : {COPY, TYPE}) {
            QTest::addRow("%s, key not touched", qPrintable(action)) << action << OathError{.kind = OathError::Kind::TouchTimeout};
            QTest::addRow("%s, password changed", qPrintable(action)) << action << OathError{.kind = OathError::Kind::PasswordRequired};
        }
    }

    void testTellsWhyThereIsNoCode()
    {
        QFETCH(const QString, action);
        QFETCH(const OathError, reason);
        connectKey({WITH_TOUCH});
        Finger finger(*m_key);
        if (reason.isAboutPassword()) {
            m_key->setPassword("set by another program");
        } else {
            finger.stayAway();
        }

        act(action, WITH_TOUCH);

        QTRY_COMPARE(shownTexts(), QStringList{errorText(reason)});
        QCOMPARE(QApplication::clipboard()->text(), QString());
        QVERIFY(finger.timesAwaited() <= 1);  // Who refuses at once does not wait for a touch
    }

    void testNotificationsKeepTheirButtons()
    {
        connectKey({PLAIN, WITH_TOUCH});
        const Finger finger(*m_key);
        act(COPY, PLAIN);
        QTRY_COMPARE(m_notifications->open().size(), 1);

        act(COPY, WITH_TOUCH);
        QTRY_COMPARE(m_notifications->open().size(), 2);

        const qsizetype updates = m_notifications->texts().size();
        QTRY_VERIFY(m_notifications->texts().size() >= updates + 2);
        const QList<FakeNotifications::Notification> open = m_notifications->open();
        QCOMPARE(open.at(0).buttons, QStringList());
        QVERIFY(open.at(1).buttons.contains("Cancel"));
    }

    void testTitleIsNameAsInKRunner()
    {
        connectKey({{.name = "60/GitHub:user"}});

        act(COPY, {.name = "60/GitHub:user"});

        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().title, "GitHub (user)");
    }

    void testNotificationsEndWithDaemon_data()
    {
        QTest::addColumn<QString>("action");
        QTest::addColumn<QString>("event");
        QTest::newRow("code") << COPY << "yubikey-oath";
        QTest::newRow("why it was not typed") << TYPE << "problem";
    }

    void testNotificationsEndWithDaemon()
    {
        QFETCH(const QString, action);
        QFETCH(const QString, event);
        connectKey({PLAIN});
        act(action, PLAIN);
        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().event, event);
        FakeNotifications::tellNumbers();

        stopDaemon();

        QTRY_COMPARE(m_notifications->open().size(), 0);
    }

    void testNotificationsCanBeSwitchedOffInSystemSettings()
    {
        setEventActions("None");
        const auto reset = qScopeGuard([] { setEventActions("Popup"); });
        connectKey({PLAIN});

        act(COPY, PLAIN);

        QTRY_COMPARE(QApplication::clipboard()->text(), PLAIN_CODE);
        QTest::qWait(500);
        QCOMPARE(m_notifications->texts(), QStringList());
    }

    /// For example if the key was only held against an NFC reader for a moment
    void testStillWaitsIfKeyDisappearsBeforeItCalculates()
    {
        rememberAccountsOfUnpluggedKey();
        act(COPY, PLAIN);
        QTRY_VERIFY(prompt());
        std::atomic<bool> isGone = false;
        VirtualPcsc::setErrorHook([&isGone](const QByteArray &command) {
            return command.startsWith(CALCULATE) && !isGone.exchange(true) ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS;
        });
        const auto noErrors = qScopeGuard([] { VirtualPcsc::setErrorHook({}); });
        plugInKey();
        QTRY_VERIFY(isGone);
        unplugKey();
        QTRY_VERIFY(prompt());
        QCOMPARE(QApplication::clipboard()->text(), QString());

        plugInKey();

        QTRY_COMPARE(QApplication::clipboard()->text(), PLAIN_CODE);
        QTRY_VERIFY(!prompt());
    }

    /// The daemon has read the key again before it gets to know that the last attempt has failed
    void testStillWaitsIfKeyIsBackAtOnce()
    {
        connectKey({PLAIN});
        HeldAnswers code(CALCULATE);
        act(COPY, PLAIN);
        QTRY_COMPARE(code.count(), 1);
        unplugKey();
        plugInKey();
        QTRY_VERIFY(isReady());

        code.release();

        QTRY_VERIFY(!QApplication::clipboard()->text().isEmpty());
        QTRY_VERIFY(!prompt());
    }

    /// The key already blinks when the daemon has read all of its accounts
    void testOneTouchIsEnoughIfKeyWasBeingRead()
    {
        rememberAccountsOfUnpluggedKey({WITH_TOUCH});
        Finger finger(*m_key);
        HeldAnswers accounts(QByteArray::fromHex("00a40001"));
        plugInKey();
        QTRY_COMPARE(accounts.count(), 1);
        act(COPY, WITH_TOUCH);
        QTest::qWait(100);
        accounts.release();
        QTRY_VERIFY(prompt());
        m_notifications->click("Cancel");
        QTRY_VERIFY(!prompt());

        act(COPY, WITH_TOUCH);

        QTRY_VERIFY(prompt());
        finger.touch();
        QTRY_COMPARE(QApplication::clipboard()->text(), CODE_WITH_TOUCH);
        QCOMPARE(m_key->commands(0xA2).size(), 1);
    }

    /// The key waits for the first account until somebody touches it, so the user has to know
    void testReplacedActionDoesNotUseKey()
    {
        connectKey({WITH_TOUCH, PLAIN, OTHER_WITH_TOUCH});
        Finger finger(*m_key);
        act(COPY, WITH_TOUCH);
        QTRY_COMPARE(finger.timesAwaited(), 1);
        act(COPY, PLAIN);
        const QDBusPendingCall reply = act(COPY, OTHER_WITH_TOUCH);
        QTRY_VERIFY(reply.isFinished());

        QTRY_VERIFY(prompt());
        QTest::qWait(1500);
        QVERIFY(prompt());
        finger.touch();
        QTRY_COMPARE(finger.timesAwaited(), 2);
        QVERIFY(prompt());
        finger.touch();

        QTRY_COMPARE(QApplication::clipboard()->text(), OTHER_CODE_WITH_TOUCH);
        QTRY_VERIFY(!prompt());
        QCOMPARE(m_key->account(PLAIN.name)->counter, 0U);
    }

    /// Nobody could read the accounts as long as the key was locked
    void testWorksAfterAnotherProgramHasRemovedPassword()
    {
        rememberAccountsOfUnpluggedKey();
        m_key->setPassword("unknown");
        plugInKey();
        QTRY_VERIFY(isReady());
        m_key->setPassword({});

        act(COPY, PLAIN);

        QTRY_COMPARE(QApplication::clipboard()->text(), PLAIN_CODE);
    }

    void testForgetEndsAction_data()
    {
        QTest::addColumn<bool>("isPluggedIn");
        QTest::newRow("waits for the key") << false;
        QTest::newRow("waits for a touch") << true;
    }

    void testForgetEndsAction()
    {
        QFETCH(const bool, isPluggedIn);
        rememberAccountsOfUnpluggedKey({WITH_TOUCH});
        const Finger finger(*m_key);
        if (isPluggedIn) {
            plugInKey();
            QTRY_VERIFY(isReady());
        }
        act(COPY, WITH_TOUCH);
        QTRY_VERIFY(prompt());

        call(DEVICE_PATH, DEVICE, "Forget", {});

        QTRY_VERIFY(!prompt());
        QTest::qWait(1500);
        QCOMPARE(m_notifications->open().size(), 0);
    }

    /// Whoever takes the key away while it blinks gets the whole time again to plug it in
    void testWaitsForKeyAsLongEachTime()
    {
        rememberAccountsOfUnpluggedKey({WITH_TOUCH});
        Finger finger(*m_key);
        act(COPY, WITH_TOUCH);
        QTRY_VERIFY(prompt());
        plugInKey();
        QTRY_COMPARE(finger.timesAwaited(), 1);
        QTest::qWait(5500);

        unplugKey();
        finger.stayAway();

        QTRY_VERIFY(prompt() && prompt()->event == "reconnect");
        QTest::qWait(1500);
        QVERIFY(prompt());
    }

    /// Nothing would change if the user plugged it in once more
    void testDoesNotAskForKeyThatIsPluggedIn()
    {
        connectKey({PLAIN});
        VirtualPcsc::setErrorHook([](const QByteArray &command) { return command.startsWith(CALCULATE) ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS; });
        const auto noErrors = qScopeGuard([] { VirtualPcsc::setErrorHook({}); });

        act(COPY, PLAIN);

        const OathError error{.kind = OathError::Kind::Pcsc, .code = static_cast<quint32>(SCARD_E_NOT_TRANSACTED)};
        QTRY_COMPARE(shownTexts(), QStringList{errorText(error)});
        QCOMPARE(m_notifications->texts().size(), 1);
    }

    void testWaitsForKeyOnlySoLong()
    {
        rememberAccountsOfUnpluggedKey();
        act(COPY, PLAIN);
        QTRY_VERIFY(prompt());
        QVERIFY2(prompt()->title.contains("YubiKey"), qPrintable(prompt()->title));

        QTRY_VERIFY_WITH_TIMEOUT(!prompt(), 7000);

        QTRY_COMPARE(shownTexts().size(), 1);
        QVERIFY2(shownTexts().first().contains("was not connected in time"), qPrintable(shownTexts().first()));
        plugInKey();
        QTRY_VERIFY(isReady());
        QTest::qWait(200);
        QCOMPARE(QApplication::clipboard()->text(), QString());
    }

    void testCancelledActionDoesNotWaitForKey()
    {
        rememberAccountsOfUnpluggedKey();
        act(COPY, PLAIN);
        QTRY_VERIFY(prompt());

        m_notifications->click("Cancel");

        QTRY_VERIFY(!prompt());
        plugInKey();
        QTRY_VERIFY(isReady());
        QTest::qWait(200);
        QCOMPARE(QApplication::clipboard()->text(), QString());
    }

    void testTellsIfKeyComesBackWithOtherPassword()
    {
        rememberAccountsOfUnpluggedKey();
        act(COPY, PLAIN);
        QTRY_VERIFY(prompt());
        m_key->setPassword("set by another program");

        plugInKey();

        QTRY_COMPARE(shownTexts(), QStringList{errorText({.kind = OathError::Kind::PasswordRequired})});
    }

    /// The user has plugged it in already
    void testDoesNotAskForKeyThatIsBeingRead()
    {
        rememberAccountsOfUnpluggedKey();
        HeldAnswers accounts(QByteArray::fromHex("00a40001"));
        plugInKey();
        QTRY_COMPARE(accounts.count(), 1);

        act(COPY, PLAIN);
        QTest::qWait(300);

        QCOMPARE(m_notifications->texts(), QStringList());
        accounts.release();
        QTRY_COMPARE(QApplication::clipboard()->text(), PLAIN_CODE);
    }

private:
    void rememberAccountsOfUnpluggedKey(const QList<VirtualAccount> &accounts = {PLAIN})
    {
        changeSettings([](OathSettings &settings) {
            settings.setEnableCredentialsCache(true);
            settings.setDeviceReconnectTimeout(5);  // the shortest one
        });
        connectKey(accounts);
        OathDatabase database;
        QVERIFY(database.initialize());
        QTRY_VERIFY(!database.getCredentials(KEY_ID).isEmpty());
        unplugKey();
    }

    /// Does the same as the module of the System Settings
    static void setEventActions(const QString &actions)
    {
        KConfig settings(QStringLiteral("krunner_yubikey.notifyrc"), KConfig::NoGlobals);
        settings.group(QStringLiteral("Event/yubikey-oath")).writeEntry("Action", actions);
        QVERIFY(settings.syncNow());
        QDBusMessage changed = QDBusMessage::createSignal("/Config", "org.kde.knotification", "reparseConfiguration");
        changed << QStringLiteral("krunner_yubikey");
        QDBusConnection("client").send(changed);
        QTest::qWait(200);
    }

    static void addActions()
    {
        QTest::addColumn<QString>("action");
        QTest::newRow("copy") << COPY;
        QTest::newRow("type") << TYPE;
    }

    static QDBusPendingCall act(const QString &action, const VirtualAccount &account)
    {
        return call(credentialPath(QString::fromUtf8(account.name)), CREDENTIAL, action, action == TYPE ? QVariantList{true} : QVariantList());
    }

    /// Waits until everything has arrived that the key has answered until now
    static void waitForKey()
    {
        auto *const account = qobject_cast<OathCredentialObject *>(
            QDBusConnection::sessionBus().objectRegisteredAt(credentialPath(QString::fromUtf8(PLAIN.name))));
        QVERIFY(account);
        QSignalSpy codes(account, &OathCredentialObject::CodeGenerated);
        call(account->objectPath(), CREDENTIAL, "GenerateCode", {});
        QVERIFY(codes.wait());
    }

    /// @return What asks the user for something
    std::optional<FakeNotifications::Notification> prompt() const
    {
        const QList<FakeNotifications::Notification> open = m_notifications->open();
        const auto found = std::ranges::find_if(open, [](const auto &notification) { return notification.buttons.contains("Cancel"); });
        return found == open.end() ? std::nullopt : std::optional(*found);
    }

    QStringList shownTexts() const
    {
        QStringList texts;
        for (const FakeNotifications::Notification &notification : m_notifications->open()) {
            texts.append(notification.text);
        }
        return texts;
    }
};

QTEST_MAIN(TestActions)
#include "test_actions.moc"
