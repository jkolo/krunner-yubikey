/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KMessageDialog>
#include <KPasswordDialog>
#include <KPasswordLineEdit>
#include <KTitleWidget>

#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QTest>

#include <algorithm>
#include <functional>
#include <memory>

#include <winscard.h>

#include "daemon/services/oath_service.h"
#include "helpers/daemon_test.h"
#include "mocks/finger.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"

using namespace YubiKeyOath::Shared;

namespace {

const VirtualAccount ACCOUNT{.name = "GitHub:user"};
const VirtualAccount OTHER_ACCOUNT{.name = "Mail:user"};
const QString PASSWORD = QStringLiteral("a password only for this test");

const QByteArray VALIDATE = QByteArray::fromHex("00a3");
const QByteArray CALCULATE_ALL = QByteArray::fromHex("00a40001");

/// @return All windows of this kind that the user sees
template<class Dialog>
QList<Dialog *> openDialogs()
{
    QList<Dialog *> dialogs;
    for (QWidget *const widget : QApplication::topLevelWidgets()) {
        if (auto *const dialog = qobject_cast<Dialog *>(widget); dialog && dialog->isVisible()) {
            dialogs << dialog;
        }
    }
    return dialogs;
}

template<class Dialog>
Dialog *openDialog()
{
    return QTest::qWaitFor([] { return !openDialogs<Dialog>().isEmpty(); }) ? openDialogs<Dialog>().first() : nullptr;
}

QPushButton *button(const QDialog *dialog, QDialogButtonBox::StandardButton kind)
{
    return dialog->findChild<QDialogButtonBox *>()->button(kind);
}

/// @return Everything that the user can read in the window
QString textOf(const QDialog *dialog)
{
    QStringList texts(dialog->windowTitle());
    for (const QLabel *const label : dialog->findChildren<QLabel *>()) {
        if (label->isVisible()) {
            texts << label->text();
        }
    }
    return texts.join('\n');
}

} // namespace

/// The windows that open when the user has chosen something in KRunner
class TestKeyDialogs : public DaemonTest
{
    Q_OBJECT

    /// Plugs in a key whose password nobody knows
    void connectLockedKey()
    {
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->setPassword(PASSWORD);
        m_key->addAccount(ACCOUNT);
        plugInKey();
        waitForLockedKey();
    }
    static void waitForLockedKey()
    {
        QTRY_COMPARE(state(), DeviceState::Ready);
        QCOMPARE(hasValidPassword(), false);
    }
    static bool hasValidPassword() { return property(DEVICE_SESSION, "HasValidPassword").toBool(); }

    static KPasswordDialog *askForPassword()
    {
        callRunner("Run", {QString("yubikey_password_error_" + KEY_ID), ""});
        return openDialog<KPasswordDialog>();
    }
    static void enter(KPasswordDialog *dialog, const QString &password)
    {
        dialog->setPassword(password);
        button(dialog, QDialogButtonBox::Ok)->click();
    }
    static QString errorIn(const KPasswordDialog *dialog) { return dialog->findChild<KTitleWidget *>()->text(); }

    std::shared_ptr<VirtualNitrokey> connectNitrokey(const Version &application)
    {
        const auto nitrokey = std::make_shared<VirtualNitrokey>(KEY_ID, application);
        nitrokey->addAccount(ACCOUNT);
        VirtualPcsc::plugIn(NITROKEY_READER, nitrokey);
        [] { QTRY_COMPARE(state(NITROKEY_PATH), DeviceState::Ready); }();
        return nitrokey;
    }
    /// @return ID that the daemon has for the only key
    QString onlyKey() const { return service()->listDevices().first()._internalDeviceId; }

private Q_SLOTS:
    void testAcceptsOnlyRightPassword()
    {
        connectLockedKey();

        KPasswordDialog *const dialog = askForPassword();
        QVERIFY(dialog);
        QVERIFY2(textOf(dialog).contains("YubiKey 5 NFC"), qPrintable(textOf(dialog)));
        enter(dialog, "wrong");

        QTRY_COMPARE(errorIn(dialog), "Wrong password");
        QVERIFY(dialog->isVisible());
        QCOMPARE(dialog->password(), QString());
        enter(dialog, PASSWORD);

        QTRY_VERIFY(openDialogs<KPasswordDialog>().isEmpty());
        QTRY_VERIFY(hasValidPassword());
        QTRY_COMPARE(m_wallet->password("yubikey_" + KEY_ID), PASSWORD);
        QTRY_VERIFY(hasAccount(ACCOUNT.name));
        QCOMPARE(m_notifications->texts(), QStringList());
    }

    /// The user can plug the key in again and does not have to enter the password once more
    void testKeepsPasswordIfKeyIsGone()
    {
        connectLockedKey();
        KPasswordDialog *const dialog = askForPassword();
        QVERIFY(dialog);
        unplugKey();

        enter(dialog, PASSWORD);

        QTRY_COMPARE(errorIn(dialog), "Device not found");
        QCOMPARE(dialog->password(), PASSWORD);
        QVERIFY(dialog->findChild<KPasswordLineEdit *>()->isAncestorOf(dialog->focusWidget()));
        plugInKey();
        waitForLockedKey();
        button(dialog, QDialogButtonBox::Ok)->click();
        QTRY_VERIFY(openDialogs<KPasswordDialog>().isEmpty());
    }

    /// KWallet may ask for a password of its own, which the user does not have to enter first
    void testShowsAccountsWhileWalletIsLocked()
    {
        connectLockedKey();
        m_wallet->lock();
        const auto openWallet = qScopeGuard([this] { m_wallet->unlock(); });

        KPasswordDialog *const dialog = askForPassword();
        QVERIFY(dialog);
        enter(dialog, PASSWORD);

        QTRY_VERIFY(hasAccount(ACCOUNT.name));
        QVERIFY(hasValidPassword());
        m_wallet->unlock();
        QTRY_COMPARE(m_wallet->password("yubikey_" + KEY_ID), PASSWORD);
        QTRY_VERIFY(openDialogs<KPasswordDialog>().isEmpty());
    }

    void testTellsIfPasswordIsNotSaved()
    {
        connectLockedKey();
        m_wallet->refuse();

        KPasswordDialog *const dialog = askForPassword();
        QVERIFY(dialog);
        enter(dialog, PASSWORD);

        QTRY_VERIFY(openDialogs<KPasswordDialog>().isEmpty());
        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().event, "problem");
        QVERIFY(hasValidPassword());
    }

    void testCanBeClosedWhileKeyChecksPassword()
    {
        connectLockedKey();
        KPasswordDialog *const dialog = askForPassword();
        QVERIFY(dialog);
        HeldAnswers answers(VALIDATE);

        enter(dialog, PASSWORD);
        QTRY_COMPARE(answers.count(), 1);
        QVERIFY(!button(dialog, QDialogButtonBox::Ok)->isEnabled());
        button(dialog, QDialogButtonBox::Cancel)->click();
        QTRY_VERIFY(openDialogs<KPasswordDialog>().isEmpty());
        answers.release();

        QTRY_VERIFY(hasValidPassword());
    }

    void testOpensEachWindowOnce()
    {
        connectLockedKey();
        QVERIFY(askForPassword());

        QVERIFY(askForPassword());
        QTest::qWait(100);

        QCOMPARE(openDialogs<KPasswordDialog>().size(), 1);
    }

    void testDeletesAccount()
    {
        connectKey({ACCOUNT, OTHER_ACCOUNT});

        choose(ACCOUNT.name, "delete");
        const KMessageDialog *const dialog = openDialog<KMessageDialog>();
        QVERIFY(dialog);
        QVERIFY2(textOf(dialog).contains("GitHub:user"), qPrintable(textOf(dialog)));
        QVERIFY2(textOf(dialog).contains("YubiKey 5 NFC"), qPrintable(textOf(dialog)));
        QVERIFY2(!textOf(dialog).contains("touch"), qPrintable(textOf(dialog)));
        QVERIFY(m_key->account(ACCOUNT.name));
        button(dialog, QDialogButtonBox::Yes)->click();

        QTRY_VERIFY(!m_key->account(ACCOUNT.name));
        QVERIFY(m_key->account(OTHER_ACCOUNT.name));
        QTRY_VERIFY(openDialogs<KMessageDialog>().isEmpty());
        QTRY_VERIFY(!hasAccount(ACCOUNT.name));
        QVERIFY(hasAccount(OTHER_ACCOUNT.name));
        QCOMPARE(m_notifications->texts(), QStringList());
    }

    /// Nobody can bring an account back, so it takes more than Enter
    void testDeletesNothingWithoutConsent_data()
    {
        QTest::addColumn<Qt::Key>("key");

        QTest::newRow("Enter") << Qt::Key_Return;
        QTest::newRow("Escape") << Qt::Key_Escape;
    }

    void testDeletesNothingWithoutConsent()
    {
        QFETCH(Qt::Key, key);
        connectKey({ACCOUNT});
        choose(ACCOUNT.name, "delete");
        KMessageDialog *const dialog = openDialog<KMessageDialog>();
        QVERIFY(dialog);
        QVERIFY(QTest::qWaitForWindowActive(dialog));

        QTest::keyClick(dialog->windowHandle(), key);

        QTRY_VERIFY(openDialogs<KMessageDialog>().isEmpty());
        QTest::qWait(100);
        QVERIFY(m_key->account(ACCOUNT.name));
    }

    /// Or else the user would answer a question about another account than the one they have chosen last
    void testAsksForEachAccount()
    {
        connectKey({ACCOUNT, OTHER_ACCOUNT});

        choose(ACCOUNT.name, "delete");
        choose(OTHER_ACCOUNT.name, "delete");
        choose(OTHER_ACCOUNT.name, "delete");

        QTRY_COMPARE(openDialogs<KMessageDialog>().size(), 2);
        QTest::qWait(100);
        QCOMPARE(openDialogs<KMessageDialog>().size(), 2);
    }

    /// The names come from QR codes that others have made
    void testShowsNamesAsTheyAre()
    {
        const VirtualAccount account{.name = "<b>Bank</b>:<i>user</i>"};
        connectKey({account});

        choose(account.name, "delete");

        const KMessageDialog *const dialog = openDialog<KMessageDialog>();
        QVERIFY(dialog);
        QVERIFY2(textOf(dialog).contains("&lt;b&gt;Bank"), qPrintable(textOf(dialog)));
    }

    /// Nobody can bring the account back
    void testWarnsWithIcon()
    {
        connectKey({{.name = "GitHub:user"}});

        choose("GitHub:user", "delete");

        const KMessageDialog *const dialog = openDialog<KMessageDialog>();
        QVERIFY(dialog);
        const QIcon warning = QApplication::style()->standardIcon(QStyle::SP_MessageBoxWarning);
        QVERIFY(std::ranges::any_of(dialog->findChildren<QLabel *>(), [&warning](const QLabel *label) {
            const QPixmap shown = label->pixmap();
            return !shown.isNull() && shown.toImage() == warning.pixmap(shown.size()).toImage();
        }));
    }

    void testDoesNotAskForNothing_data()
    {
        QTest::addColumn<std::function<void()>>("prepare");
        QTest::addColumn<QString>("problem");

        QTest::newRow("no such account") << std::function([this] { connectKey({ACCOUNT}); }) << "Credential not found on the device";
        QTest::newRow("locked key") << std::function([this] { connectLockedKey(); }) << "Enter the password of the device first";
        QTest::newRow("key unplugged") << std::function([this] {
            connectKey({ACCOUNT});
            unplugKey();
        }) << "Device not found";
        QTest::newRow("accounts not read") << std::function([this] {
            VirtualPcsc::setErrorHook([](const QByteArray &command) {
                return command.startsWith(CALCULATE_ALL) ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS;
            });
            m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
            plugInKey();
            QTRY_COMPARE(state(), DeviceState::Error);
        }) << "Could not access the device (PC/SC error 0x80100016)";
    }

    /// Something in the meantime can have deleted the account that KRunner still shows
    void testDoesNotAskForNothing()
    {
        QFETCH(std::function<void()>, prepare);
        prepare();

        choose("Mail:somebody", "delete");

        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().title, "Mail:somebody");
        QTEST(m_notifications->open().first().text, "problem");
        QVERIFY(openDialogs<KMessageDialog>().isEmpty());
    }

    /// It takes the user longer to answer than the key to tell its accounts
    void testAsksWhileKeyIsBeingRead()
    {
        connectKey({ACCOUNT});
        unplugKey();
        HeldAnswers answers(CALCULATE_ALL);
        plugInKey();
        QTRY_COMPARE(answers.count(), 1);

        choose(ACCOUNT.name, "delete");

        KMessageDialog *const dialog = openDialog<KMessageDialog>();
        QVERIFY(dialog);
        answers.release();
        QTRY_VERIFY(hasAccount(ACCOUNT.name));
        button(dialog, QDialogButtonBox::Yes)->click();
        QTRY_VERIFY(!m_key->account(ACCOUNT.name));
    }

    void testTellsWhyAccountIsStillThere()
    {
        connectKey({ACCOUNT});
        choose(ACCOUNT.name, "delete");
        const KMessageDialog *const dialog = openDialog<KMessageDialog>();
        QVERIFY(dialog);
        unplugKey();

        button(dialog, QDialogButtonBox::Yes)->click();

        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().event, "problem");
        QCOMPARE(m_notifications->open().first().title, "GitHub:user");
        QCOMPARE(m_notifications->open().first().text, "Device not found");
    }

    void testAsksForTouchToDelete_data()
    {
        QTest::addColumn<Version>("application");
        QTest::addColumn<bool>("asks");

        QTest::newRow("deletes at once") << Version(4, 11, 0) << false;
        QTest::newRow("first one that waits") << Version(4, 12, 0) << true;
        QTest::newRow("newer") << Version(4, 14, 0) << true;
    }

    void testAsksForTouchToDelete()
    {
        QFETCH(Version, application);
        QFETCH(bool, asks);
        const auto nitrokey = connectNitrokey(application);
        Finger finger(*nitrokey);

        choose(ACCOUNT.name, "delete", onlyKey());
        const KMessageDialog *const dialog = openDialog<KMessageDialog>();
        QVERIFY(dialog);
        QCOMPARE(textOf(dialog).contains("touch"), asks);
        button(dialog, QDialogButtonBox::Yes)->click();

        if (asks) {
            QTRY_COMPARE(finger.timesAwaited(), 1);
            QTRY_COMPARE(m_notifications->open().size(), 1);
            QCOMPARE(m_notifications->open().first().event, "touch");
            QCOMPARE(m_notifications->open().first().buttons, QStringList());  // Nothing can stop the key any more
            FakeNotifications::tellNumbers();
            finger.touch();
        }
        QTRY_VERIFY(!nitrokey->account(ACCOUNT.name));
        QTRY_COMPARE(m_notifications->open().size(), 0);
        QCOMPARE(m_notifications->texts().isEmpty(), !asks);
    }

    void testKeepsAccountWithoutTouch()
    {
        const auto nitrokey = connectNitrokey(Version(4, 14, 0));
        Finger finger(*nitrokey);
        choose(ACCOUNT.name, "delete", onlyKey());
        const KMessageDialog *const dialog = openDialog<KMessageDialog>();
        QVERIFY(dialog);
        button(dialog, QDialogButtonBox::Yes)->click();
        QTRY_COMPARE(m_notifications->open().size(), 1);
        FakeNotifications::tellNumbers();

        finger.stayAway();

        QTRY_COMPARE(m_notifications->open().size(), 1);
        QTRY_COMPARE(m_notifications->open().first().event, "problem");
        QCOMPARE(m_notifications->open().first().text, "The device was not touched in time");
        QVERIFY(nitrokey->account(ACCOUNT.name));
    }
};

QTEST_MAIN(TestKeyDialogs)
#include "test_key_dialogs.moc"
