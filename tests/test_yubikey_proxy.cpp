/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QDeadlineTimer>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <utility>

#include "helpers/daemon_process.h"
#include "helpers/private_session.h"
#include "shared/dbus/oath_credential_proxy.h"
#include "shared/dbus/oath_device_proxy.h"
#include "shared/dbus/oath_device_session_proxy.h"
#include "shared/dbus/oath_manager_proxy.h"
#include "shared/ui/change_password_dialog_helper.h"
#include "shared/ui/password_dialog_helper.h"

using namespace YubiKeyOath::Shared;

/**
 * @brief Tests what the plugin and the settings module learn from the finished daemon
 */
class TestYubiKeyProxy : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_session.start());
        QVERIFY(m_daemon.start());
        QVERIFY(OathManagerProxy::instance()->isDaemonAvailable());
        QTest::qWait(200);

        m_daemon.send("plug in");
        // KRunner can be busy with something else while the key gets ready, so this does not run the event loop
        for (const QDeadlineTimer end(5000); DaemonProcess::state() != DeviceState::Ready && !end.hasExpired();) {
            QThread::msleep(10);
        }

        QTRY_VERIFY(session() && session()->state() == DeviceState::Ready);
        QTRY_VERIFY(credential());
    }

    void testKnowsKey()
    {
        QCOMPARE(device()->name(), QStringLiteral("YubiKey 5 NFC"));
        QVERIFY(!device()->requiresPassword());

        const DeviceInfo info = device()->toDeviceInfo(session());
        QCOMPARE(info.deviceName, device()->name());
        QCOMPARE(info.state, DeviceState::Ready);
        QCOMPARE(info.lastSeen, session()->lastSeen());
    }

    void testKnowsAccount()
    {
        QCOMPARE(OathManagerProxy::instance()->getAllCredentials(), QList{credential()});
        QCOMPARE(credential()->fullName(), QStringLiteral("GitHub:user"));
        QCOMPARE(credential()->issuer(), QStringLiteral("GitHub"));
        QCOMPARE(credential()->username(), QStringLiteral("user"));
        QCOMPARE(credential()->type(), QStringLiteral("HOTP"));
        QCOMPARE(credential()->digits(), 6);
        QCOMPARE(credential()->deviceId(), QStringLiteral("1234567890abcdef"));
        QVERIFY(!credential()->requiresTouch());
    }

    void testGetsCode()
    {
        QSignalSpy codes(credential(), &OathCredentialProxy::codeGenerated);

        credential()->generateCode();

        QTRY_COMPARE(codes.size(), 1);
        QCOMPARE(codes.first().at(2).toString(), QString());
        QCOMPARE(codes.first().at(0).toString(), QStringLiteral("755224"));  // RFC 4226
    }

    void testChangesName()
    {
        const QSignalSpy changes(device(), &OathDeviceProxy::detailsChanged);

        QVERIFY(device()->setName(" Work "));

        QTRY_COMPARE(changes.size(), 1);
        QCOMPARE(device()->name(), QStringLiteral("Work"));
    }

    void testNoticesThatKeyIsUnplugged()
    {
        m_daemon.send("unplug");

        QTRY_VERIFY(!session()->isConnected());
    }

    void testNoticesWhatIsNewAboutKey()
    {
        m_daemon.send("tell more");
        m_daemon.send("plug in");

        QTRY_COMPARE(device()->deviceModel().name(), QStringLiteral("YubiKey 5C NFC"));
        QCOMPARE(device()->serialNumber(), 12345678U);
        QCOMPARE(device()->formFactor(), QStringLiteral("USB-C Keychain"));
        QCOMPARE(device()->name(), QStringLiteral("Work"));

        m_daemon.send("unplug");
        QTRY_VERIFY(!session()->isConnected());
    }

    void testTellsThatPasswordIsNotSaved_data()
    {
        QTest::addColumn<bool>("isNew");
        QTest::addColumn<bool>("isClosed");
        QTest::newRow("enter it") << false << false;
        QTest::newRow("enter it and close the window") << false << true;
        QTest::newRow("change it") << true << false;
        QTest::newRow("change it and close the window") << true << true;
    }

    /// There is no KWallet in here. The key has accepted the password nevertheless, so nobody has to try it again.
    void testTellsThatPasswordIsNotSaved()
    {
        QFETCH(const bool, isNew);
        QFETCH(const bool, isClosed);
        m_daemon.send("plug in password");
        QTRY_COMPARE(session()->state(), DeviceState::Ready);
        QTRY_VERIFY(device()->requiresPassword());
        if (isNew) {
            ChangePasswordDialogHelper::showDialog(KEY_ID, "Work", true, OathManagerProxy::instance(), this, {});
        } else {
            PasswordDialogHelper::showDialog(KEY_ID, "Work", OathManagerProxy::instance(), this, {});
        }
        const QPointer<QDialog> dialog = visibleWindow<QDialog>();
        QVERIFY(dialog);
        QString password = QStringLiteral("password");
        const QList<QLineEdit *> fields = dialog->findChildren<QLineEdit *>();
        for (QLineEdit *const field : fields) {
            if (field->echoMode() == QLineEdit::Password) {
                field->setText(std::exchange(password, QStringLiteral("other")));  // only the first one asks for the old password
            }
        }

        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        if (isClosed) {
            dialog->close();  // does not wait for the answer of the key
        }

        QTRY_VERIFY(!dialog);
        QTRY_VERIFY(visibleWindow<QMessageBox>());
        auto *const message = visibleWindow<QMessageBox>();
        QCOMPARE(message->text(), "The device has accepted the password, but it could not be saved in KWallet");
        message->close();
        m_daemon.send("unplug");
        QTRY_VERIFY(!session()->isConnected());
    }

    void testNoticesThatKeyIsForgotten()
    {
        const QSignalSpy forgotten(OathManagerProxy::instance(), &OathManagerProxy::deviceDisconnected);

        device()->forget();

        QTRY_COMPARE(forgotten.size(), 1);
        QVERIFY(!device());
    }

private:
    static OathDeviceProxy *device() { return OathManagerProxy::instance()->getDevice(KEY_ID); }
    static OathDeviceSessionProxy *session() { return OathManagerProxy::instance()->getDeviceSession(KEY_ID); }
    static OathCredentialProxy *credential() { return device()->credentials().value(0); }

    template<class Window>
    static Window *visibleWindow()
    {
        const QWidgetList widgets = QApplication::topLevelWidgets();
        for (QWidget *const widget : widgets) {
            if (auto *const window = qobject_cast<Window *>(widget); window && window->isVisible()) {
                return window;
            }
        }
        return nullptr;
    }

    static inline const QString KEY_ID = QStringLiteral("dev_1234567890abcdef");

    PrivateSession m_session;
    DaemonProcess m_daemon;
};

QTEST_MAIN(TestYubiKeyProxy)
#include "test_yubikey_proxy.moc"
