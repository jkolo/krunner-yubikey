/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KMessageWidget>
#include <KPasswordLineEdit>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDBusPendingReply>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <QThread>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <optional>

#include "daemon/oath/oath_device_manager.h"
#include "daemon/services/credential_service.h"
#include "daemon/ui/add_credential_dialog.h"
#include "helpers/daemon_test.h"
#include "mocks/finger.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"
#include "shared/types/yubikey_value_types.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString NAME = QStringLiteral("GitHub:user");
const QString SECRET = QStringLiteral("JBSWY3DPEHPK3PXP");
const QString LONGEST_NAME(64, QLatin1Char('x'));  ///< that a key does not cut off
const QString WAITING = QStringLiteral("Waiting for device connection");
const QStringList SAVED = {QStringLiteral("Credential 'GitHub:user' has been added successfully")};
const QString PASSWORD = QStringLiteral("a password only for this test");

// How commands of the YKOATH protocol begin
const QByteArray PUT = QByteArray::fromHex("0001");
const QByteArray CALCULATE_ALL = QByteArray::fromHex("00a40001");  ///< reads the accounts of a key that was plugged in

using UserAction = void (*)(AddCredentialDialog *);
using Key = std::shared_ptr<VirtualOathDevice>;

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

    /// The user chooses the key in KRunner already
    void testOpensDialogForChosenKey()
    {
        plugIn(nitrokey());
        connectKey({});

        callRunner("Run", {"add-oath-to-562721119", ""});

        QTRY_VERIFY(openDialog());
        const auto [keys, chosen] = entry(openDialog(), QStringLiteral("Nitrokey 3"));
        QCOMPARE(keys->currentIndex(), chosen);
        callRunner("Run", {"add-oath-to-562721119", ""});
        QTest::qWait(100);
        QCOMPARE(std::ranges::count_if(QApplication::topLevelWidgets(), &isOpenDialog), 1);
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

        QTRY_COMPARE(messageText(dialog), QStringLiteral("Enter the password of the device first"));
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

        Q_EMIT tools().devices->credentialCacheFetchedForDevice(KEY_ID, {});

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
        dialog->findChild<QCheckBox *>()->setChecked(true);

        scanButton(dialog)->click();

        QTRY_VERIFY2(messageText(dialog).contains(QStringLiteral("scanned successfully")), qPrintable(messageText(dialog)));
        pressEnter(dialog);
        QTRY_VERIFY(!openDialog());
        const std::optional<VirtualAccount> account = m_key->account("Shop:alice");
        QVERIFY(account);
        QCOMPARE(account->type, OathType::HOTP);
        QCOMPARE(account->digits, 8);
        QCOMPARE(account->counter, 5U);
        QVERIFY(account->touch);  // The user has chosen that, and no QR code says anything about it
    }

    void testTakesEveryNumberFromQrCode_data()
    {
        QTest::addColumn<QByteArray>("uri");
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<quint32>("counter");
        QTest::newRow("long period") << QByteArray("otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP&period=600")
                                     << QByteArray("600/Shop:alice") << 0U;
        QTest::newRow("high counter") << QByteArray("otpauth://hotp/Shop:alice?secret=JBSWY3DPEHPK3PXP&counter=1500000")
                                      << QByteArray("Shop:alice") << 1500000U;
    }

    /// With another number, all codes would be wrong
    void testTakesEveryNumberFromQrCode()
    {
        QFETCH(const QByteArray, uri);
        QFETCH(const QByteArray, name);
        connectKey({});
        m_kwin->setScreen(FakeKWin::screenWithQrCode(uri));
        add({}, {});
        const AddCredentialDialog *const dialog = openDialog();
        QVERIFY(dialog);
        scanButton(dialog)->click();
        QTRY_VERIFY2(messageText(dialog).contains(QStringLiteral("scanned successfully")), qPrintable(messageText(dialog)));

        pressEnter(dialog);

        QTRY_VERIFY(!openDialog());
        const std::optional<VirtualAccount> account = m_key->account(name);
        QVERIFY(account);
        QTEST(static_cast<quint32>(account->counter), "counter");
    }

    void testTellsWhatIsMissing()
    {
        connectKey({});
        add({}, {});
        const AddCredentialDialog *const dialog = openDialog();
        QVERIFY(dialog);

        buttonBox(dialog)->button(QDialogButtonBox::Ok)->click();

        QCOMPARE(messageText(dialog), QStringLiteral("Issuer is required"));
    }

    /// Another program gives us one account after the other
    void testOpensOneWindowForEachAccount()
    {
        connectKey({});

        add("GitHub:user", {});
        add("GitLab:user", {});
        add("GitLab:user", {});

        QCOMPARE(std::ranges::count_if(QApplication::topLevelWidgets(), &isOpenDialog), 2);
    }

    /// Nobody would notice that one of them is missing
    void testOpensOneWindowForEachSecret()
    {
        connectKey({});

        add({}, {});
        add({}, "JBSWY3DPEHPK3PXP");
        add({}, "GEZDGNBVGY3TQOJQ");
        add({}, "GEZDGNBVGY3TQOJQ");

        QCOMPARE(std::ranges::count_if(QApplication::topLevelWidgets(), &isOpenDialog), 3);
    }

    void testWorksWithoutDatabase()
    {
        restartWithoutDatabase();
        connectKey({});

        const AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        pressEnter(dialog);

        QTRY_VERIFY(m_key->account(NAME.toUtf8()));
    }

    /// Then it is not known any more which key it was
    void testDoesNotWaitForUnknownKey()
    {
        restartWithoutDatabase();
        connectKey({});
        unplugKey();

        const AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        pressEnter(dialog);

        QCOMPARE(messageText(dialog), QStringLiteral("No devices available"));
    }

    void testOffersOnlyWhatKeyCanDo_data()
    {
        QTest::addColumn<Key>("key");
        QTest::addColumn<bool>("touch");
        QTest::addColumn<bool>("sha512");
        const auto yubiKey = [](const Version &firmware) -> Key { return std::make_shared<VirtualYubiKey>(KEY_ID, firmware); };
        const auto neo = std::make_shared<VirtualYubiKey>(KEY_ID, Version(0, 2, 1));
        neo->setOtp(Version(3, 4, 0), 0);
        QTest::newRow("YubiKey NEO") << Key(neo) << false << false;
        QTest::newRow("YubiKey 4.2.5") << yubiKey(Version(4, 2, 5)) << false << false;
        QTest::newRow("YubiKey 4.2.6") << yubiKey(Version(4, 2, 6)) << true << false;
        QTest::newRow("YubiKey 4.3.1") << yubiKey(Version(4, 3, 1)) << true << true;
        QTest::newRow("YubiKey 4 FIPS") << yubiKey(Version(4, 4, 5)) << true << false;
        QTest::newRow("YubiKey 5") << yubiKey(Version(5, 4, 3)) << true << true;
        QTest::newRow("Nitrokey 3") << nitrokey() << true << false;
    }

    void testOffersOnlyWhatKeyCanDo()
    {
        QFETCH(const Key, key);
        const QString path = plugIn(key);

        call(path, DEVICE, "AddCredential", {"", "", "", "", 0, 0, 0, false});

        QTRY_VERIFY(openDialog());
        const AddCredentialDialog *const dialog = openDialog();
        QTEST(dialog->findChild<QCheckBox *>()->isEnabled(), "touch");
        const auto [list, sha512] = entry(dialog, "SHA512");
        QTEST(list->model()->flags(list->model()->index(sha512, 0)).testFlag(Qt::ItemIsEnabled), "sha512");
    }

    /// Each key in the list can be able to do something else
    void testKeepsWishForTouch()
    {
        const QString neoId = QStringLiteral("0000000000000001");
        VirtualPcsc::plugIn(QStringLiteral("Other reader"), std::make_shared<VirtualYubiKey>(neoId, Version(0, 2, 1)));
        QTRY_VERIFY(tools().devices->getDevice(neoId));
        connectKey({});

        call(DEVICE_PATH, DEVICE, "AddCredential", {NAME, "", "", "", 0, 0, 0, true});

        QTRY_VERIFY(openDialog());
        const auto *const touch = openDialog()->findChild<QCheckBox *>();
        QVERIFY(touch->isChecked());
        const auto [keys, neo] = entry(openDialog(), QStringLiteral("YubiKey NEO"));
        const int key = keys->currentIndex();
        QVERIFY(key != neo);
        keys->setCurrentIndex(neo);
        QVERIFY(!touch->isChecked());
        keys->setCurrentIndex(key);
        QVERIFY(touch->isChecked());
    }

    /// A scanned code can ask for more than the dialog offers. With another algorithm its codes would be wrong.
    void testRefusesScannedAccountThatKeyCannotUse()
    {
        const Key key = nitrokey();
        const QString path = plugIn(key);
        m_kwin->setScreen(FakeKWin::screenWithQrCode("otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP&algorithm=SHA512"));
        call(path, DEVICE, "AddCredential", {"", "", "", "", 0, 0, 0, false});
        QTRY_VERIFY(openDialog());
        const AddCredentialDialog *const dialog = openDialog();
        scanButton(dialog)->click();
        QTRY_VERIFY2(messageText(dialog).contains(QStringLiteral("scanned successfully")), qPrintable(messageText(dialog)));

        pressEnter(dialog);

        QCOMPARE(messageText(dialog), QStringLiteral("The device cannot calculate codes with SHA512"));
        QCOMPARE(key->commands(0x01).size(), 0);
    }

    /// A Nitrokey stores such an account without a word and then never gives a code for it
    void testRefusesAccountThatKeyCannotUse_data()
    {
        QTest::addColumn<Key>("key");
        QTest::addColumn<QString>("algorithm");
        QTest::addColumn<bool>("touch");
        QTest::newRow("SHA512 on a Nitrokey") << nitrokey() << "SHA512" << false;
        QTest::newRow("touch on an old YubiKey")
            << Key(std::make_shared<VirtualYubiKey>(KEY_ID, Version(4, 2, 5))) << "SHA1" << true;
    }

    void testRefusesAccountThatKeyCannotUse()
    {
        QFETCH(const Key, key);
        QFETCH(const QString, algorithm);
        QFETCH(const bool, touch);
        const QString path = plugIn(key);

        const QDBusPendingReply<AddCredentialResult> reply =
            call(path, DEVICE, "AddCredential", {NAME, SECRET, QString("TOTP"), algorithm, 0, 0, 0, touch});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(reply.value().message, QStringLiteral("The device does not support this"));
        QCOMPARE(reply.value().status, QStringLiteral("Error"));
        QCOMPARE(key->commands(0x01).size(), 0);
    }

    void testAsksForTouch_data()
    {
        QTest::addColumn<bool>("isTouched");
        QTest::newRow("touched") << true;
        QTest::newRow("not touched") << false;
    }

    /// A Nitrokey stores such an account only after a touch
    void testAsksForTouch()
    {
        QFETCH(const bool, isTouched);
        const auto key = std::make_shared<VirtualNitrokey>(KEY_ID);
        Finger finger(*key);
        const QString path = plugIn(key);
        call(path, DEVICE, "AddCredential", {NAME, SECRET, "", "", 0, 0, 0, true});
        QTRY_COMPARE(finger.timesAwaited(), 1);
        finger.touch();
        QTRY_VERIFY(key->account(NAME.toUtf8()));
        QTRY_COMPARE(m_notifications->open().size(), 0);
        m_notifications->clear();

        call(path, DEVICE, "AddCredential", {"Shop:alice", "", "", "", 0, 0, 0, true});
        QTRY_VERIFY(openDialog());
        const AddCredentialDialog *const dialog = openDialog();
        dialog->findChild<KPasswordLineEdit *>()->setPassword(SECRET);
        buttonBox(dialog)->button(QDialogButtonBox::Ok)->click();

        QTRY_COMPARE(finger.timesAwaited(), 2);
        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().event, "touch");
        QCOMPARE(m_notifications->open().first().buttons, QStringList());
        const QString request = QStringLiteral("Touch the device to save the credential");
        QTRY_COMPARE(visibleLabels(dialog, {request}), QStringList(request));
        QVERIFY(std::ranges::all_of(dialog->findChildren<QLabel *>(), &showsWholeText));
        FakeNotifications::tellNumbers();

        if (isTouched) {
            finger.touch();
            QTRY_VERIFY(!openDialog());
            QVERIFY(key->account("Shop:alice"));
        } else {
            finger.stayAway();
            QTRY_COMPARE(messageText(dialog), QStringLiteral("The device was not touched in time"));
            QVERIFY(!key->account("Shop:alice"));
        }
        const auto asks = [](const auto &notification) { return notification.event == "touch"; };
        QTRY_VERIFY(std::ranges::none_of(m_notifications->open(), asks));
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

    void testReadsEveryKindOfPicture_data()
    {
        QTest::addColumn<QImage::Format>("format");
        QTest::newRow("the one of KWin") << QImage::Format_RGBA8888_Premultiplied;
        QTest::newRow("lines with filling bytes") << QImage::Format_RGB888;
        QTest::newRow("more than 8 bits for each color") << QImage::Format_RGBA64_Premultiplied;
    }

    /// KWin sends the picture in the format that suits the screens
    void testReadsEveryKindOfPicture()
    {
        QFETCH(const QImage::Format, format);
        connectKey({});
        m_kwin->setScreen(FakeKWin::screenWithQrCode("otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP").copy(0, 0, 1201, 700).convertToFormat(format));
        add({}, {});
        QTRY_VERIFY(openDialog());
        const AddCredentialDialog *const dialog = openDialog();

        scanButton(dialog)->click();

        QTRY_VERIFY(!messageText(dialog).isEmpty());
        QCOMPARE(dialog->findChild<KPasswordLineEdit *>()->password(), "JBSWY3DPEHPK3PXP");
    }

    void testWaitsForSlowDesktop()
    {
        connectKey({});
        m_kwin->setScreen(FakeKWin::screenWithQrCode("otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP"));
        add({}, {});
        QTRY_VERIFY(openDialog());
        const AddCredentialDialog *const dialog = openDialog();
        QMutexLocker noAnswer(&m_kwin->answer);
        QMutexLocker noMoreOfPicture(&m_kwin->restOfPicture);
        const QObject scope;
        QTimer::singleShot(200, &scope, [&noAnswer] { noAnswer.unlock(); });
        QTimer::singleShot(1700, &scope, [&noMoreOfPicture] { noMoreOfPicture.unlock(); });

        QElapsedTimer waited;
        waited.start();
        scanButton(dialog)->click();

        QVERIFY2(waited.elapsed() < 150, "The daemon has waited for the answer");
        QTRY_VERIFY(!messageText(dialog).isEmpty());
        QCOMPARE(dialog->findChild<KPasswordLineEdit *>()->password(), "JBSWY3DPEHPK3PXP");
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

        const auto [list, hotp] = entry(dialog, "HOTP");
        list->setCurrentIndex(hotp);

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
    void testRefusesUnknownAlgorithm_data()
    {
        QTest::addColumn<QString>("algorithm");
        QTest::addColumn<QString>("secret");
        QTest::newRow("other name of a known one") << "SHA-256" << SECRET;
        QTest::newRow("not for OATH") << "MD5" << SECRET;
        QTest::newRow("with a dialog") << "MD5" << QString();
    }

    /// With another algorithm, all codes would be wrong
    void testRefusesUnknownAlgorithm()
    {
        QFETCH(const QString, algorithm);
        QFETCH(const QString, secret);
        connectKey({});

        const QDBusPendingReply<AddCredentialResult> reply =
            call(DEVICE_PATH, DEVICE, "AddCredential", {NAME, secret, QString("TOTP"), algorithm, 0, 0, 0, false});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(reply.value().status, QStringLiteral("Error"));
        QCOMPARE(reply.value().message, QStringLiteral("Invalid algorithm (must be SHA1, SHA256, or SHA512)"));
        QVERIFY(!openDialog());
        QVERIFY(!m_key->account(NAME.toUtf8()));
    }

    void testAddsAccountWithoutDialog()
    {
        connectKey({{.name = NAME.toUtf8()}});

        const AddCredentialResult result = add(NAME, SECRET);

        QCOMPARE(result.status, QStringLiteral("Success"));
        QCOMPARE(m_key->account(NAME.toUtf8())->secret.first(10), QByteArray::fromHex("48656c6c6f21deadbeef"));
        QVERIFY(!openDialog());
    }

    void testKeepsAccountsWithLongerNames_data()
    {
        QTest::addColumn<Version>("firmware");
        QTest::addColumn<bool>("canAdd");
        QTest::newRow("before the fault") << Version(4, 0, 0) << true;
        QTest::newRow("first version with the fault") << Version(4, 0, 1) << false;
        QTest::newRow("last version with the fault") << Version(4, 3, 4) << false;
        QTest::newRow("first version without the fault") << Version(4, 3, 5) << true;
        QTest::newRow("today") << Version(5, 4, 3) << true;
    }

    /// Some versions overwrite an account whose name only begins like the new one
    void testKeepsAccountsWithLongerNames()
    {
        QFETCH(const Version, firmware);
        QFETCH(const bool, canAdd);
        const QByteArray longerName = NAME.toUtf8() + '2';
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID, firmware);
        m_key->addAccount({.name = longerName});
        plugIn(m_key);

        const AddCredentialResult result = add(NAME, SECRET);

        QCOMPARE(result.status, canAdd ? "Success" : "Error");
        QCOMPARE(m_key->account(NAME.toUtf8()).has_value(), canAdd);
        QVERIFY(m_key->account(longerName));
        if (!canAdd) {
            QCOMPARE(result.message, "This device would overwrite another credential whose name begins in the same way. "
                                     "Choose a different name.");
        }
    }

    void testReplacesAccountOfSameNameOnly_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("canReplace");
        QTest::newRow("same name") << LONGEST_NAME << true;
        QTest::newRow("the same only after the key has cut it off") << LONGEST_NAME + QLatin1Char('y') << false;
    }

    /// Nobody can know that this name is taken before it is cut off
    void testReplacesAccountOfSameNameOnly()
    {
        QFETCH(const QString, name);
        QFETCH(const bool, canReplace);
        connectKey({{.name = LONGEST_NAME.toUtf8(), .type = OathType::HOTP}});

        const AddCredentialResult result = add(name, SECRET);

        QCOMPARE(result.status, canReplace ? "Success" : "Error");
        QCOMPARE(m_key->account(LONGEST_NAME.toUtf8())->type, canReplace ? OathType::TOTP : OathType::HOTP);
    }

    /// Many services show the secret in groups
    void testAcceptsSecretInGroups_data()
    {
        QTest::addColumn<QString>("secret");
        QTest::newRow("spaces") << "jbsw y3dp ehpk 3pxp";
        QTest::newRow("hyphens") << "JBSW-Y3DP-EHPK-3PXP";
        QTest::newRow("spaces of a web page") << QStringLiteral("JBSW\u00A0Y3DP\u00A0EHPK\u00A03PXP");
    }

    void testAcceptsSecretInGroups()
    {
        QFETCH(const QString, secret);
        connectKey();

        const AddCredentialResult result = add(NAME, secret);

        QCOMPARE(result.status, QStringLiteral("Success"));
        QCOMPARE(m_key->account(NAME.toUtf8())->secret.first(10), QByteArray::fromHex("48656c6c6f21deadbeef"));
    }

    void testDoesNotAddAccountToKeyThatIsOffline()
    {
        connectKey({});
        unplugKey();

        const AddCredentialResult result = add(NAME, SECRET);

        QCOMPARE(result.status, QStringLiteral("Error"));
        QVERIFY(!openDialog());
    }

    void testReturnsNameOfAccount_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("period");
        QTest::addColumn<QString>("nameOnKey");
        QTest::newRow("usual period") << NAME << 30 << NAME;
        QTest::newRow("other period") << NAME << 60 << QStringLiteral("60/GitHub:user");
        QTest::newRow("name too long for the key") << QString(70, QLatin1Char('x')) << 30 << QString(64, QLatin1Char('x'));
        QTest::newRow("name that begins like a period") << QStringLiteral("24/7 Support:user") << 30 << QStringLiteral("30/24/7 Support:user");
    }

    /// It can be another one than the name in the call
    void testReturnsNameOfAccount()
    {
        QFETCH(const QString, name);
        QFETCH(const int, period);
        QFETCH(const QString, nameOnKey);
        connectKey({});

        const AddCredentialResult result = add(name, SECRET, period);

        QCOMPARE(result.status, QStringLiteral("Success"));
        QCOMPARE(result.message, nameOnKey);
        QVERIFY(m_key->account(nameOnKey.toUtf8()));
    }

    /// A key only knows the whole name, in which a period can stand in front
    void testDoesNotTakeNameForPeriod()
    {
        connectKey({});

        add(QStringLiteral("24/7 Support:user"), SECRET);

        QTRY_COMPARE(tools().credentials->getCredentials(KEY_ID).size(), 1);
        const OathCredential account = tools().credentials->getCredentials(KEY_ID).first();
        QCOMPARE(account.issuer, QStringLiteral("24/7 Support"));
        QCOMPARE(account.account, QStringLiteral("user"));
        QCOMPARE(account.period, 30);
    }

private:
    static Key nitrokey() { return std::make_shared<VirtualNitrokey>(KEY_ID); }

    /// Plugs in a key of any brand and waits until the daemon has read its accounts
    /// @return The path of its object
    static QString plugIn(const Key &key)
    {
        const bool isNitrokey = std::dynamic_pointer_cast<VirtualNitrokey>(key) != nullptr;
        const QString path = isNitrokey ? NITROKEY_PATH : DEVICE_PATH;
        VirtualPcsc::plugIn(isNitrokey ? NITROKEY_READER : READER, key);
        [&path] { QTRY_COMPARE(state(path), DeviceState::Ready); }();
        return path;
    }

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

    static bool isOpenDialog(const QWidget *widget) { return qobject_cast<const AddCredentialDialog *>(widget) != nullptr; }

    static AddCredentialDialog *openDialog()
    {
        const QWidgetList widgets = QApplication::topLevelWidgets();
        const auto dialog = std::ranges::find_if(widgets, &isOpenDialog);
        return dialog == widgets.end() ? nullptr : qobject_cast<AddCredentialDialog *>(*dialog);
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

    /// @return The list with this entry, and its place in there
    static std::pair<QComboBox *, int> entry(const AddCredentialDialog *dialog, const QString &start)
    {
        const QList<QComboBox *> lists = dialog->findChildren<QComboBox *>();
        for (QComboBox *const list : lists) {
            if (const int index = list->findText(start, Qt::MatchStartsWith); index >= 0) {
                return {list, index};
            }
        }
        qFatal("The dialog offers no %s", qPrintable(start));
    }

    static QString messageText(const AddCredentialDialog *dialog)
    {
        return dialog->findChild<KMessageWidget *>()->text();
    }

    /// Which of the texts can be seen in the dialog
    static bool showsWholeText(const QLabel *label)
    {
        if (!label->isVisible()) {
            return true;
        }
        return label->wordWrap() ? label->heightForWidth(label->width()) <= label->height() : label->sizeHint().width() <= label->width();
    }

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
