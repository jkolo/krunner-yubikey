/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KConfigGroup>
#include <KSharedConfig>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDateTime>
#include <QSignalSpy>
#include <QTest>

#include <memory>

#include "daemon/actions/notifier.h"
#include "fakes/fake_notifications.h"
#include "helpers/private_session.h"
#include "oath_settings.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;
using namespace std::chrono_literals;

namespace {

const DeviceModel YUBIKEY_5C_NFC(0x01000AFF);
const QString ACCOUNT = QStringLiteral("GitHub:user");
const QString KEY = QStringLiteral("Work");

GenerateCodeResult validFor(int seconds)
{
    return {.code = QStringLiteral("755224"), .validUntil = QDateTime::currentSecsSinceEpoch() + seconds};
}

} // namespace

class TestNotifier : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_bus.start());
        m_desktop = m_bus.offer<FakeNotifications>();
        QVERIFY(m_desktop);
    }

    void init()
    {
        m_settings = std::make_unique<OathSettings>();
        m_notifier = std::make_unique<Notifier>(*m_settings);
    }

    void cleanup()
    {
        m_desktop->msToAnswer = 0;
        FakeNotifications::tellNumbers();
        m_notifier.reset();
        QTRY_COMPARE(m_desktop->open().size(), 0);
        QTest::qWait(150);  // until the last updates are through
        m_desktop->clear();
    }

    /// This has to be the first test, because KNotification asks only once what the desktop can do
    void testClosesBeforeAnythingIsKnownAboutDesktop()
    {
        m_desktop->msToAnswer = 200;
        m_notifier->askForTouch(KEY, YUBIKEY_5C_NFC, 15s).reset();
        QTest::qWait(700);
        QCOMPARE(m_desktop->open().size(), 0);
    }

    /// The key can answer sooner than the desktop
    void testClosesAtOnce()
    {
        m_desktop->msToAnswer = 200;
        m_notifier->askForTouch(KEY, YUBIKEY_5C_NFC, 15s).reset();
        QTRY_COMPARE(m_desktop->texts().size(), 1);
        QTRY_COMPARE(m_desktop->open().size(), 0);
    }

    void testShowsCode()
    {
        m_notifier->showCode(ACCOUNT, validFor(25), YUBIKEY_5C_NFC, 40s);

        QTRY_COMPARE(m_desktop->open().size(), 1);
        const FakeNotifications::Notification shown = m_desktop->open().first();
        QCOMPARE(shown.event, "yubikey-oath");
        QCOMPARE(shown.title, ACCOUNT);
        QCOMPARE(shown.icon, "yubikey-5c-nfc");
        QCOMPARE(shown.urgency, 2);
        QVERIFY(shown.isPersistent);
        QVERIFY2(shown.text == "755224 (copied) • expires in 25s" || shown.text == "755224 (copied) • expires in 24s", qPrintable(shown.text));
        QCOMPARE(shown.buttons, QStringList());
        QTRY_COMPARE(m_desktop->open().first().text, "755224 (copied) • expires in 23s");
    }

    /// Codes of HOTP accounts do not expire
    void testShowsCodeWithoutLimit()
    {
        m_notifier->showCode(ACCOUNT, {.code = "755224"}, YUBIKEY_5C_NFC, 1s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        QCOMPARE(m_desktop->open().first().text, "755224 (copied)");
        QTRY_COMPARE(m_desktop->open().size(), 0);
    }

    void testCodeExpires()
    {
        m_notifier->showCode(ACCOUNT, validFor(1), YUBIKEY_5C_NFC, 3s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        QTRY_COMPARE(m_desktop->open().first().text, "755224 (copied) • expired");
        QTRY_COMPARE(m_desktop->open().size(), 0);
        QTest::qWait(1200);
        QCOMPARE(m_desktop->open().size(), 0);  // no update has brought it back
    }

    /// Plasma would refuse a new notification that repeats the last one
    void testShowsSameCodeAgain()
    {
        m_notifier->showCode(ACCOUNT, {.code = "755224"}, YUBIKEY_5C_NFC, 1s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        m_notifier->showCode(ACCOUNT, {.code = "755224"}, YUBIKEY_5C_NFC, 2s);
        QTest::qWait(1500);
        QCOMPARE(m_desktop->open().size(), 1);
        QTRY_COMPARE(m_desktop->open().size(), 0);
    }

    void testNewCodeReplacesLastOne()
    {
        m_notifier->showCode(ACCOUNT, {.code = "755224"}, YUBIKEY_5C_NFC, 20s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        m_notifier->showCode("Other:user", {.code = "287082"}, DeviceModel::nitrokey3(), 20s);
        QTRY_COMPARE(m_desktop->open().first().text, "287082 (copied)");
        QCOMPARE(m_desktop->open().size(), 1);
        QCOMPARE(m_desktop->open().first().title, "Other:user");
        QCOMPARE(m_desktop->open().first().icon, "nitrokey-3a");
    }

    /// The desktop tells only later that it has closed the last one
    void testNextCodeEndsIfLastOneIsClosedLate()
    {
        m_desktop->msToClose = 400;
        m_notifier->showCode(ACCOUNT, {.code = "755224"}, YUBIKEY_5C_NFC, 1s);
        QTest::qWait(1200);
        QCOMPARE(m_desktop->open().size(), 1);
        m_notifier->showCode("Other:user", {.code = "287082"}, YUBIKEY_5C_NFC, 1s);
        QTRY_VERIFY(m_desktop->texts().contains("287082 (copied)"));
        QTRY_COMPARE(m_desktop->open().size(), 0);
    }

    /// KNotification sends a change only 100 ms later. If the desktop got it after the wish to close, it would show the
    /// notification again, for good.
    void testClosesNotificationThatHasJustChanged()
    {
        std::unique_ptr<Countdown> countdown = m_notifier->askForTouch("My key", YUBIKEY_5C_NFC, 10s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        m_desktop->msToClose = 200;

        countdown->setDetails("changed");
        countdown.reset();

        QTRY_COMPARE(m_desktop->open().size(), 0);
        QTest::qWait(500);
        QCOMPARE(m_desktop->open().size(), 0);
    }

    void testShowsNextCodeAfterUserHasClosedLastOne()
    {
        m_notifier->showCode(ACCOUNT, {.code = "755224"}, YUBIKEY_5C_NFC, 20s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        m_desktop->dismiss();
        QTest::qWait(1200);
        QCOMPARE(m_desktop->open().size(), 0);
        m_notifier->showCode(ACCOUNT, {.code = "755224"}, YUBIKEY_5C_NFC, 20s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
    }

    void testCountsDown()
    {
        std::unique_ptr<Countdown> countdown = m_notifier->askForTouch(KEY, YUBIKEY_5C_NFC, 15s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        const FakeNotifications::Notification shown = m_desktop->open().first();
        QCOMPARE(shown.event, "touch");
        QCOMPARE(shown.title, "Touch 'Work'");
        QCOMPARE(shown.text, "Timeout in 15s");
        QCOMPARE(shown.icon, "yubikey-5c-nfc");
        QCOMPARE(shown.urgency, 2);
        QTRY_COMPARE(m_desktop->open().first().text, "Timeout in 13s");
        QCOMPARE(m_desktop->texts(), QStringList({"Timeout in 15s", "Timeout in 14s", "Timeout in 13s"}));

        countdown.reset();
        QTRY_COMPARE(m_desktop->open().size(), 0);
    }

    void testAsksWithoutLimit()
    {
        const std::unique_ptr<Countdown> countdown = m_notifier->askForTouch(KEY, YUBIKEY_5C_NFC, 0s);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        QCOMPARE(m_desktop->open().first().text, QString());
    }

    void testTellsAboutKeyboard()
    {
        const std::unique_ptr<Countdown> countdown = m_notifier->askToReleaseKeys(15s);
        countdown->setDetails("Pressed keys: <Shift>");
        QTRY_COMPARE(m_desktop->open().size(), 1);
        QTRY_COMPARE(m_desktop->open().first().text, "Pressed keys: &lt;Shift&gt;<br/>Timeout in 14s");
        QCOMPARE(m_desktop->open().first().event, "modifier");
        QCOMPARE(m_desktop->open().first().urgency, 1);
        QCOMPARE(m_desktop->open().first().buttons, QStringList());
    }

    void testCancel()
    {
        const std::unique_ptr<Countdown> countdown = m_notifier->askForKey(KEY, YUBIKEY_5C_NFC, 15s);
        const QSignalSpy cancelled(countdown.get(), &Countdown::cancelled);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        QCOMPARE(m_desktop->open().first().title, "Connect 'Work'");
        QTest::qWait(100);  // until the program knows the number

        m_desktop->click("Cancel");

        QTRY_COMPARE(cancelled.count(), 1);
        QTRY_COMPARE(m_desktop->open().size(), 0);
        QTest::qWait(1200);
        QCOMPARE(m_desktop->open().size(), 0);
        QCOMPARE(cancelled.count(), 1);
    }

    void testClosingIsNoCancel()
    {
        const std::unique_ptr<Countdown> countdown = m_notifier->askForKey(KEY, YUBIKEY_5C_NFC, 15s);
        const QSignalSpy cancelled(countdown.get(), &Countdown::cancelled);
        QTRY_COMPARE(m_desktop->open().size(), 1);
        QTest::qWait(100);

        m_desktop->dismiss();

        QTest::qWait(1200);
        QCOMPARE(m_desktop->open().size(), 0);
        QCOMPARE(cancelled.count(), 0);
    }

    void testProblemsAndInformation()
    {
        m_notifier->showProblem(ACCOUNT, "Wrong <b>");
        QTRY_COMPARE(m_desktop->open().size(), 1);
        const FakeNotifications::Notification problem = m_desktop->open().first();
        QCOMPARE(problem.event, "problem");
        QCOMPARE(problem.title, ACCOUNT);
        QCOMPARE(problem.text, "Wrong &lt;b&gt;");
        QCOMPARE(problem.urgency, 2);

        m_notifier->showInfo(ACCOUNT, "Added");
        QTRY_COMPARE(m_desktop->open().size(), 2);
        QCOMPARE(m_desktop->open().last().event, "info");
        QVERIFY(!m_desktop->open().last().isPersistent);
        QTest::qWait(100);
        m_desktop->dismiss();                              // the desktop would do it after a while
        QTRY_COMPARE_WITH_TIMEOUT(m_desktop->open().size(), 0, 11s);
    }

    void testShowsNothingIfSwitchedOff_data()
    {
        QTest::addColumn<bool>("inSystemSettings");
        QTest::newRow("in our settings") << false;
        QTest::newRow("in the System Settings") << true;
    }

    void testShowsNothingIfSwitchedOff()
    {
        QFETCH(const bool, inSystemSettings);
        KConfig systemSettings(QStringLiteral("krunner_yubikey.notifyrc"), KConfig::NoGlobals);
        const auto setActions = [&systemSettings](const QString &actions) {
            for (const char *event : {"yubikey-oath", "touch", "problem", "info"}) {
                KConfigGroup group = systemSettings.group(QStringLiteral("Event/") + event);
                group.writeEntry("Action", actions);
            }
            QVERIFY(systemSettings.syncNow());
            // The module of the System Settings tells all programs in the same way
            QDBusMessage changed = QDBusMessage::createSignal("/Config", "org.kde.knotification", "reparseConfiguration");
            changed << QStringLiteral("krunner_yubikey");
            QDBusConnection(FakeNotifications::SERVICE).send(changed);
            QTest::qWait(200);
        };
        if (inSystemSettings) {
            setActions("None");
        } else {
            m_settings->setShowNotifications(false);
        }

        m_notifier->showCode(ACCOUNT, validFor(25), YUBIKEY_5C_NFC, 2s);
        m_notifier->showProblem(ACCOUNT, "Problem");
        m_notifier->showInfo(ACCOUNT, "Information");
        const std::unique_ptr<Countdown> countdown = m_notifier->askForTouch(KEY, YUBIKEY_5C_NFC, 15s);
        const QSignalSpy cancelled(countdown.get(), &Countdown::cancelled);

        QTest::qWait(1500);
        QCOMPARE(m_desktop->texts(), QStringList());
        QCOMPARE(cancelled.count(), 0);
        if (inSystemSettings) {
            setActions("Popup");
        }
    }

private:
    PrivateSession m_bus;
    FakeNotifications *m_desktop = nullptr;
    std::unique_ptr<OathSettings> m_settings;
    std::unique_ptr<Notifier> m_notifier;
};

QTEST_MAIN(TestNotifier)
#include "test_notifier.moc"
