/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KConfigGroup>
#include <KSharedConfig>

#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <QWidget>

#include <algorithm>
#include <memory>
#include <thread>

#include "daemon/oath/oath_device.h"
#include "daemon/oath_dbus_service.h"
#include "daemon/services/oath_service.h"
#include "daemon/storage/oath_database.h"
#include "helpers/private_session.h"
#include "mocks/virtual_pcsc.h"
#include "mocks/virtual_yubikey.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString KEY_ID = QStringLiteral("1234567890abcdef");
const QString DEVICE_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/devices/dev_") + KEY_ID;
const QString CREDENTIAL_PATH = DEVICE_PATH + QStringLiteral("/credentials/github_colon_user");
const QString DEVICE = QStringLiteral("pl.jkolo.yubikey.oath.Device");
const QString DEVICE_SESSION = QStringLiteral("pl.jkolo.yubikey.oath.DeviceSession");
const QString CREDENTIAL = QStringLiteral("pl.jkolo.yubikey.oath.Credential");
const QString READER = QStringLiteral("Yubico YubiKey OTP+FIDO+CCID 00 00");

/// Its code is always 123456
class KeyWithCode : public VirtualYubiKey
{
public:
    using VirtualYubiKey::VirtualYubiKey;

protected:
    QByteArray execute(const Command &command) override
    {
        const QByteArray answer = VirtualYubiKey::execute(command);
        return command.instruction == 0xA2 ? QByteArray::fromHex("7605060001e2409000") : answer;
    }
};

} // namespace

/**
 * @brief Tests the whole daemon except main(), with a virtual key and a message bus of its own
 */
class TestOathDBusService : public QObject
{
    Q_OBJECT

public:
    /// Or else it would use the clipboard of whoever runs this test
    static void initMain() { qputenv("QT_QPA_PLATFORM", "offscreen"); }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_session.start());
        QVERIFY(QDBusConnection::connectToBus(m_session.busAddress(), "client").isConnected());
    }

    void init()
    {
        VirtualPcsc::reset();
        m_daemon = std::make_unique<OathDBusService>();
    }

    void cleanup()
    {
        m_daemon.reset();
        VirtualPcsc::setCommandHook({});
        QCOMPARE(VirtualPcsc::misuse(), QStringList());
        QCOMPARE(VirtualPcsc::openHandles(), 0);
        QCOMPARE(VirtualPcsc::openContexts(), 0);
    }

    /// main() does this when another daemon is already running
    void testStopsBeforeItWasRunning()
    {
        m_daemon.reset();
    }

    void testStopsWithKey()
    {
        connectKey();

        m_daemon.reset();
    }

    void testStopsWithOpenDialog()
    {
        connectKey();
        call(DEVICE_PATH, DEVICE, "AddCredential", {"", "", "", "", 0, 0, 0, false});
        QTRY_VERIFY(std::ranges::any_of(QApplication::topLevelWidgets(), &QWidget::isVisible));

        m_daemon.reset();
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
        QSemaphore commands;
        QSemaphore answers;
        VirtualPcsc::setCommandHook([&commands, &answers] {
            commands.release();
            answers.acquire();
        });
        const QDBusPendingCall reply = QDBusConnection("client").asyncCall(request);
        QTRY_VERIFY(commands.available() > 0);
        const std::jthread key([&answers] {
            QThread::msleep(200);
            answers.release(1000);
        });

        m_daemon.reset();

        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
    }

    void testStoresResultOfRequestThatEndsWhileItStops()
    {
        connectKey();
        OathDatabase database;
        QVERIFY(database.initialize());
        QVERIFY(database.setRequiresPassword(KEY_ID, true));
        QSemaphore commands;
        QSemaphore answers;
        VirtualPcsc::setCommandHook([&commands, &answers] {
            commands.release();
            answers.acquire();
        });
        call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"password"});  // the key has none, which is what gets stored
        QTRY_VERIFY(commands.available() > 0);
        const std::jthread key([&answers] {
            QThread::msleep(200);
            answers.release(1000);
        });

        m_daemon.reset();

        QVERIFY(!database.requiresPassword(KEY_ID));
    }

    /// cleanup() checks that the GUI thread does not wait for the key
    void testCopiesCodeWhenKeyComesBack()
    {
        // Or else a key that is not there has no credentials
        KConfigGroup settings(KSharedConfig::openConfig("yubikey-oathrc"), "General");
        settings.writeEntry("EnableCredentialsCache", true);
        settings.sync();
        const auto restoreSettings = qScopeGuard([&settings] {
            settings.deleteEntry("EnableCredentialsCache");
            settings.sync();
        });
        m_daemon.reset();
        m_daemon = std::make_unique<OathDBusService>();
        connectKey();
        OathDatabase database;
        QVERIFY(database.initialize());
        QTRY_VERIFY(!database.getCredentials(KEY_ID).isEmpty());
        VirtualPcsc::unplug(READER);
        QTRY_VERIFY(!device());
        QApplication::clipboard()->clear();

        const QDBusPendingCall reply = QDBusConnection("client").asyncCall(message(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {}));
        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
        VirtualPcsc::plugIn(READER, m_key);

        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("123456"));
    }

private:
    static QDBusMessage message(const QString &path, const QString &interface, const QString &method,
                                const QVariantList &arguments)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(QDBusConnection::sessionBus().baseService(), path, interface, method);
        call.setArguments(arguments);
        return call;
    }

    static void call(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments)
    {
        QDBusConnection("client").asyncCall(message(path, interface, method, arguments));
    }

    void connectKey()
    {
        m_key = std::make_shared<KeyWithCode>(KEY_ID);
        m_key->addAccount({.name = "GitHub:user"});
        VirtualPcsc::plugIn(READER, m_key);

        // The daemon has created the object for the credential when it knows what is on the key
        QTRY_VERIFY(device() && QDBusConnection::sessionBus().objectRegisteredAt(CREDENTIAL_PATH));
        QTRY_COMPARE(device()->state(), DeviceState::Ready);
    }

    [[nodiscard]] OathDevice *device() const { return m_daemon->findChild<OathService *>()->getDevice(KEY_ID); }

    PrivateSession m_session;
    std::shared_ptr<VirtualYubiKey> m_key;
    std::unique_ptr<OathDBusService> m_daemon;
};

QTEST_MAIN(TestOathDBusService)
#include "test_oath_dbus_service.moc"
