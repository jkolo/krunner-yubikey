/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KMessageWidget>

#include <QApplication>
#include <QComboBox>
#include <QDBusPendingReply>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <optional>

#include "daemon/oath/oath_device_manager.h"
#include "daemon/services/oath_service.h"
#include "daemon/ui/add_credential_dialog.h"
#include "helpers/daemon_test.h"
#include "mocks/virtual_pcsc.h"
#include "shared/types/yubikey_value_types.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString NAME = QStringLiteral("GitHub:user");
const QString SECRET = QStringLiteral("JBSWY3DPEHPK3PXP");
const QString WAITING = QStringLiteral("Waiting for device connection");
const QStringList SAVED = {QStringLiteral("Credential 'GitHub:user' has been added successfully")};
const QString PASSWORD = QStringLiteral("a password only for this test");

// How commands of the YKOATH protocol begin
const QByteArray PUT = QByteArray::fromHex("0001");
const QByteArray CALCULATE_ALL = QByteArray::fromHex("00a40001");  ///< reads the accounts of a key that was plugged in

using UserAction = void (*)(AddCredentialDialog *);

} // namespace

/**
 * @brief Tests how an account gets onto a key, with the dialog and without
 *
 * KRunner sends an empty name and secret to make the daemon open the dialog, also for a key that is not plugged in.
 */
class TestAddCredential : public DaemonTest
{
    Q_OBJECT

private Q_SLOTS:
    void testOpensDialogIfDataAreMissing_data()
    {
        QTest::addColumn<bool>("connected");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("secret");
        QTest::newRow("key connected") << true << QString() << QString();
        QTest::newRow("key offline") << false << QString() << QString();
        QTest::newRow("only secret missing") << true << NAME << QString();
        QTest::newRow("only name missing") << true << QString() << SECRET;
    }

    void testOpensDialogIfDataAreMissing()
    {
        QFETCH(const bool, connected);
        QFETCH(const QString, name);
        QFETCH(const QString, secret);
        connectKey({});
        if (!connected) {
            unplugKey();
        }

        const AddCredentialResult result = add(name, secret);

        QCOMPARE(result.status, QStringLiteral("Interactive"));
        const AddCredentialDialog *const dialog = openDialog();
        QVERIFY(dialog);
        QVERIFY(dialog->isVisible());
        QVERIFY2(dialog->thread() == qApp->thread(), "Widgets only work on the GUI thread");
    }

    void testDialogWritesOnceKeyIsReady_data()
    {
        QTest::addColumn<bool>("pluggedInBeforeSubmitting");
        QTest::addColumn<QString>("password");
        QTest::newRow("offline when submitted") << false << QString();
        QTest::newRow("still initializing when submitted") << true << QString();
        QTest::newRow("offline when submitted, with password") << false << PASSWORD;
        QTest::newRow("still initializing when submitted, with password") << true << PASSWORD;
    }

    /// A key that has just been plugged in cannot be written yet: its password is still being loaded
    void testDialogWritesOnceKeyIsReady()
    {
        QFETCH(const bool, pluggedInBeforeSubmitting);
        QFETCH(const QString, password);
        connectKey({}, password);
        unplugKey();
        HeldAnswers accounts(CALCULATE_ALL);
        if (pluggedInBeforeSubmitting) {
            plugInKey();
            QTRY_COMPARE(accounts.count(), 1);
        }
        const AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        pressEnter(dialog);
        if (!pluggedInBeforeSubmitting) {
            plugInKey();
            QTRY_COMPARE(accounts.count(), 1);
        }
        QTRY_COMPARE(visibleLabels(dialog, {WAITING}), QStringList(WAITING));

        accounts.release();

        QTRY_VERIFY2(!openDialog(), "The dialog did not close, so the account was not saved");
        QCOMPARE(writes(), 1);
        QTRY_COMPARE(m_notifications->texts(), SAVED);
    }

    /// The user can enter the password in the meantime and try again
    void testDialogTellsThatPasswordIsMissing()
    {
        const AddCredentialDialog *const dialog = openWaitingDialog();
        QVERIFY(dialog);
        m_key->setPassword(PASSWORD);

        plugInKey();

        QTRY_COMPARE(messageText(dialog), QStringLiteral("Password required but not available"));
        QCOMPARE(writes(), 0);

        call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {PASSWORD});
        QTRY_COMPARE(m_wallet->password(QStringLiteral("yubikey_") + KEY_ID), PASSWORD);
        pressEnter(dialog);
        QTRY_VERIFY(!openDialog());
        QCOMPARE(writes(), 1);
    }

    void testDialogKeepsWaitingIfKeyIsUnplugged_data()
    {
        QTest::addColumn<bool>("pluggedInAgain");
        QTest::newRow("still unplugged") << false;
        QTest::newRow("plugged in again") << true;
    }

    /// The news that a key is ready can arrive after the key has been pulled out
    void testDialogKeepsWaitingIfKeyIsUnplugged()
    {
        QFETCH(const bool, pluggedInAgain);
        connectKey({});
        unplugKey();
        const AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        pressEnter(dialog);
        HeldAnswers accounts(CALCULATE_ALL);
        if (pluggedInAgain) {
            plugInKey();
            QTRY_COMPARE(accounts.count(), 1);
        }

        Q_EMIT service()->getDeviceManager()->credentialCacheFetchedForDevice(KEY_ID, {});

        accounts.release();
        if (!pluggedInAgain) {
            plugInKey();
        }
        QTRY_VERIFY2(!openDialog(), "The dialog did not close, so the account was not saved");
        QCOMPARE(writes(), 1);
    }

    /// The account has been read from the fields already, so a change would be lost without a word
    void testOnlyCancelIsUsableWhileWaiting()
    {
        const AddCredentialDialog *const dialog = openWaitingDialog();
        QVERIFY(dialog);

        QTest::keyClick(dialog->windowHandle(), Qt::Key_Tab);

        QCOMPARE(dialog->focusWidget(), buttonBox(dialog)->button(QDialogButtonBox::Cancel));
    }

    void testClosingDialogCancelsWaitForKey_data()
    {
        QTest::addColumn<UserAction>("close");
        QTest::newRow("Cancel button") << UserAction([](AddCredentialDialog *dialog) {
            const QPushButton *const cancel = buttonBox(dialog)->button(QDialogButtonBox::Cancel);
            // Click where the button is, so that anything on top of it gets the click instead
            QTest::mouseClick(dialog->windowHandle(), Qt::LeftButton, {}, cancel->mapTo(dialog, cancel->rect().center()));
        });
        QTest::newRow("Escape") << UserAction([](AddCredentialDialog *dialog) {
            QTest::keyClick(dialog->windowHandle(), Qt::Key_Escape);
        });
        QTest::newRow("window closed") << UserAction([](AddCredentialDialog *dialog) { dialog->close(); });
    }

    void testClosingDialogCancelsWaitForKey()
    {
        QFETCH(const UserAction, close);
        AddCredentialDialog *const dialog = openWaitingDialog();
        QVERIFY(dialog);
        close(dialog);
        QTRY_VERIFY2(!openDialog(), "The dialog is still there and still holds the secret");

        plugInKey();

        QTRY_VERIFY(isReady());
        stopDaemon();  // this waits for everything that the daemon still does with the key
        QCOMPARE(writes(), 0);
    }

    void testClosingDialogCancelsWaitForBusyKey()
    {
        connectKey({});
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        VirtualPcsc::setCardsInUse(true);
        pressEnter(dialog);
        QTRY_VERIFY(VirtualPcsc::isCardAwaited());
        dialog->close();

        VirtualPcsc::setCardsInUse(false);

        stopDaemon();
        QCOMPARE(writes(), 0);
    }

    /// Then it is too late to cancel, so the user has to learn that the account was saved
    void testClosingDialogDuringWriteStillReportsSuccess()
    {
        connectKey({});
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        HeldAnswers written(PUT);
        pressEnter(dialog);
        QTRY_COMPARE(written.count(), 1);
        dialog->close();
        QTRY_VERIFY(!openDialog());

        written.release();

        QTRY_COMPARE(m_notifications->texts(), SAVED);
    }

    void testDialogSavesOnlyOnce_data()
    {
        QTest::addColumn<UserAction>("submit");
        QTest::newRow("Enter twice in a text field") << UserAction([](AddCredentialDialog *dialog) {
            pressEnter(dialog);
            pressEnter(dialog);
        });
        QTest::newRow("Enter twice on the button") << UserAction([](AddCredentialDialog *dialog) {
            buttonBox(dialog)->button(QDialogButtonBox::Ok)->setFocus();
            pressEnter(dialog);
            pressEnter(dialog);
        });
        QTest::newRow("scan a QR code in between") << UserAction([](AddCredentialDialog *dialog) {
            QWidget *const field = dialog->focusWidget();
            pressEnter(dialog);
            scanButton(dialog)->setFocus();
            QTest::keyClick(dialog->windowHandle(), Qt::Key_Space);
            field->setFocus();
            pressEnter(dialog);
        });
    }

    /// While saving, an overlay keeps the mouse away from the dialog, but the keyboard still works
    void testDialogSavesOnlyOnce()
    {
        QFETCH(const UserAction, submit);
        connectKey({});
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        VirtualPcsc::setCardsInUse(true);
        const qsizetype readings = countReadings();

        submit(dialog);

        VirtualPcsc::setCardsInUse(false);
        QTRY_VERIFY(!openDialog());
        stopDaemon();
        QCOMPARE(countReadings() - readings, 2);  // whether the name is free, and what is on the key afterwards
        QCOMPARE(writes(), 1);
    }

    void testDialogDoesNotOverwriteAccount_data()
    {
        QTest::addColumn<int>("period");
        QTest::addColumn<QString>("nameOnKey");
        QTest::newRow("default period") << 30 << NAME;
        QTest::newRow("other period") << 60 << QStringLiteral("60/") + NAME;
    }

    void testDialogDoesNotOverwriteAccount()
    {
        QFETCH(const int, period);
        QFETCH(const QString, nameOnKey);
        connectKey({{.name = nameOnKey.toUtf8()}});
        const AddCredentialDialog *const dialog = openFilledDialog(period);
        QVERIFY(dialog);

        pressEnter(dialog);

        QTRY_VERIFY2(messageText(dialog).contains(QStringLiteral("already exists")), qPrintable(messageText(dialog)));
        QCOMPARE(writes(), 0);

        // The dialog stays usable: typing goes to the first field, so another name can be tried
        QVERIFY(scanButton(dialog)->isEnabled());
        QTest::keyClick(dialog->windowHandle(), Qt::Key_2);
        pressEnter(dialog);
        QTRY_VERIFY(!openDialog());
        QCOMPARE(writes(), 1);
    }

    void testFillsFieldsFromQrCode()
    {
        connectKey({});
        m_kwin->setScreen(FakeKWin::screenWithQrCode(
            "otpauth://hotp/Shop:alice?secret=JBSWY3DPEHPK3PXP&issuer=Shop&digits=8&counter=5"));
        add({}, {});
        const AddCredentialDialog *const dialog = openDialog();
        QVERIFY(dialog);

        scanButton(dialog)->click();

        QTRY_VERIFY2(messageText(dialog).contains(QStringLiteral("scanned successfully")), qPrintable(messageText(dialog)));
        pressEnter(dialog);
        QTRY_VERIFY(!openDialog());
        const std::optional<VirtualAccount> account = m_key->account("Shop:alice");
        QVERIFY(account);
        QCOMPARE(account->type, OathType::HOTP);
        QCOMPARE(account->digits, 8);
        QCOMPARE(account->counter, 5U);
    }

    void testExplainsWhyThereIsNoQrCode_data()
    {
        QTest::addColumn<QImage>("screen");
        QTest::addColumn<QString>("explanation");
        QImage empty(800, 600, QImage::Format_RGBA8888_Premultiplied);
        empty.fill(Qt::darkBlue);
        QTest::newRow("nothing on the screen") << empty << QStringLiteral("No QR code found");
        QTest::newRow("not allowed to see the screen") << QImage() << QStringLiteral("Screenshot capture failed");
    }

    void testExplainsWhyThereIsNoQrCode()
    {
        QFETCH(const QImage, screen);
        QFETCH(const QString, explanation);
        connectKey({});
        m_kwin->setScreen(screen);
        const AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);

        scanButton(dialog)->click();

        QTRY_VERIFY2(messageText(dialog).contains(explanation), qPrintable(messageText(dialog)));
        pressEnter(dialog);
        QTRY_VERIFY(!openDialog());
        QCOMPARE(writes(), 1);
    }

    void testCanBeClosedDuringScan()
    {
        connectKey({});
        m_kwin->setScreen(FakeKWin::screenWithQrCode("otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP"));
        add({}, {});
        AddCredentialDialog *const dialog = openDialog();
        QVERIFY(dialog);
        QMutexLocker noMoreOfPicture(&m_kwin->restOfPicture);
        scanButton(dialog)->click();

        dialog->close();

        QTRY_VERIFY(!openDialog());
        noMoreOfPicture.unlock();
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::processEvents();
    }

    void testShowsOnlyFieldsOfChosenType()
    {
        connectKey({});
        const AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        QCOMPARE(visibleLabels(dialog, {"Period:", "Initial Counter:"}), QStringList("Period:"));

        const QList<QComboBox *> lists = dialog->findChildren<QComboBox *>();
        for (QComboBox *const list : lists) {
            if (const int hotp = list->findText("HOTP", Qt::MatchStartsWith); hotp >= 0) {
                list->setCurrentIndex(hotp);
            }
        }

        QCOMPARE(visibleLabels(dialog, {"Period:", "Initial Counter:"}), QStringList("Initial Counter:"));
    }

    /// The overlay animates the dots itself
    void testWaitsWithoutDotsInText()
    {
        const AddCredentialDialog *const dialog = openWaitingDialog();
        QVERIFY(dialog);

        QTRY_COMPARE(visibleLabels(dialog, {WAITING, WAITING + QStringLiteral("...")}), QStringList(WAITING));
    }

    /// Unlike the dialog, such a call replaces an account of the same name
    void testAddsAccountWithoutDialog()
    {
        connectKey({{.name = NAME.toUtf8()}});

        const AddCredentialResult result = add(NAME, SECRET);

        QCOMPARE(result.status, QStringLiteral("Success"));
        QCOMPARE(m_key->account(NAME.toUtf8())->secret.first(10), QByteArray::fromHex("48656c6c6f21deadbeef"));
        QVERIFY(!openDialog());
    }

    void testDoesNotAddAccountToKeyThatIsOffline()
    {
        connectKey({});
        unplugKey();

        const AddCredentialResult result = add(NAME, SECRET);

        QCOMPARE(result.status, QStringLiteral("Error"));
        QVERIFY(!openDialog());
    }

    void testReturnsPathOfAccount_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("period");
        QTest::addColumn<QString>("nameOnKey");
        QTest::newRow("usual period") << NAME << 30 << NAME;
        QTest::newRow("other period") << NAME << 60 << QStringLiteral("60/GitHub:user");
        QTest::newRow("name too long for the key") << QString(70, QLatin1Char('x')) << 30 << QString(64, QLatin1Char('x'));
    }

    /// The daemon names the object after the account that it finds on the key
    void testReturnsPathOfAccount()
    {
        QFETCH(const QString, name);
        QFETCH(const int, period);
        QFETCH(const QString, nameOnKey);
        connectKey({});

        const AddCredentialResult result = add(name, SECRET, period);

        QCOMPARE(result.status, QStringLiteral("Success"));
        QCOMPARE(result.message, credentialPath(nameOnKey));
        QTRY_VERIFY(hasObject(nameOnKey));
    }

private:
    /// Calls AddCredential the way KRunner does: parameters left out here have their default values
    static AddCredentialResult add(const QString &name, const QString &secret, int period = 0)
    {
        const QDBusPendingReply<AddCredentialResult> reply =
            call(DEVICE_PATH, DEVICE, "AddCredential", {name, secret, QString(), QString(), 0, period, 0, false});
        if (!QTest::qWaitFor([&reply] { return reply.isFinished(); }, 30'000)) {  // D-Bus itself waits 25 s
            return AddCredentialResult(QStringLiteral("No reply"));
        }
        return reply.isError() ? AddCredentialResult(reply.error().message()) : reply.value();
    }

    /// @return How often the daemon has read the accounts of the key
    [[nodiscard]] qsizetype countReadings() const
    {
        return m_key->commands(0xA4).removeIf([](const QByteArray &command) { return command.startsWith(CALCULATE_ALL); });
    }

    static AddCredentialDialog *openDialog()
    {
        const QWidgetList widgets = QApplication::topLevelWidgets();
        for (QWidget *widget : widgets) {
            if (auto *dialog = qobject_cast<AddCredentialDialog *>(widget)) {
                return dialog;
            }
        }
        return nullptr;
    }

    /// Opens the dialog and types the secret, which leaves the keyboard focus in that field
    static AddCredentialDialog *openFilledDialog(int period = 0)
    {
        add(NAME, QString(), period);
        AddCredentialDialog *const dialog = openDialog();
        if (!dialog || !QTest::qWaitForWindowActive(dialog)) {
            return nullptr;
        }
        const QList<QLineEdit *> fields = dialog->findChildren<QLineEdit *>();
        const auto secret = std::ranges::find(fields, QLineEdit::Password, &QLineEdit::echoMode);
        if (secret == fields.end()) {
            return nullptr;
        }
        QTest::mouseClick(*secret, Qt::LeftButton);
        QTest::keyClicks(*secret, SECRET);
        return dialog;
    }

    /// Submits the dialog for a key that the daemon knows, but that is not plugged in
    AddCredentialDialog *openWaitingDialog()
    {
        connectKey({});
        unplugKey();
        AddCredentialDialog *const dialog = openFilledDialog();
        if (dialog) {
            pressEnter(dialog);
        }
        return dialog;
    }

    static QDialogButtonBox *buttonBox(const AddCredentialDialog *dialog)
    {
        return dialog->findChild<QDialogButtonBox *>();
    }

    static QPushButton *scanButton(const AddCredentialDialog *dialog)
    {
        const QList<QPushButton *> buttons = dialog->findChildren<QPushButton *>();
        return *std::ranges::find_if(buttons, [](const QPushButton *button) {
            return button->text().contains(QStringLiteral("QR"));
        });
    }

    static QString messageText(const AddCredentialDialog *dialog)
    {
        return dialog->findChild<KMessageWidget *>()->text();
    }

    /// Which of the texts can be seen in the dialog
    static QStringList visibleLabels(const AddCredentialDialog *dialog, QStringList texts)
    {
        const QList<QLabel *> labels = dialog->findChildren<QLabel *>();
        texts.removeIf([&labels](const QString &text) {
            return std::ranges::none_of(labels, [&text](const QLabel *label) {
                return label->isVisible() && label->text() == text;
            });
        });
        return texts;
    }

    static void pressEnter(const AddCredentialDialog *dialog)
    {
        QTest::keyClick(dialog->windowHandle(), Qt::Key_Return);
    }
};

QTEST_MAIN(TestAddCredential)
#include "test_add_credential.moc"
