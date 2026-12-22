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
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QThread>
#include <QWidget>
#include <QtEndian>

#include <algorithm>
#include <memory>
#include <thread>

#include "daemon/oath/oath_device.h"
#include "daemon/oath_dbus_service.h"
#include "daemon/services/credential_service.h"
#include "daemon/services/oath_service.h"
#include "daemon/storage/oath_database.h"
#include "daemon/utils/credential_id_encoder.h"
#include "helpers/log_capture.h"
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
const QString PROPERTIES = QStringLiteral("org.freedesktop.DBus.Properties");
const QString READER = QStringLiteral("Yubico YubiKey OTP+FIDO+CCID 00 00");

/// This time step began in 2017 and ends in 2065, so a code stays the same during a test: the one for count 1
constexpr int LONG_PERIOD = 1500000000;

/// Shows nothing, but the daemon does not even try to show a notification if nobody could
class Notifications : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Notifications")

public:
    Notifications()
    {
        QDBusConnection bus = QDBusConnection::sessionBus();
        m_registered = bus.registerObject(QStringLiteral("/org/freedesktop/Notifications"), this, QDBusConnection::ExportAllSlots)
            && bus.registerService(SERVICE);
    }
    ~Notifications() override { QDBusConnection::sessionBus().unregisterService(SERVICE); }
    Q_DISABLE_COPY_MOVE(Notifications)

    [[nodiscard]] bool isRegistered() const { return m_registered; }
    [[nodiscard]] const QStringList &texts() const { return m_texts; }

public Q_SLOTS:
    // NOLINTNEXTLINE(readability-identifier-naming) - the names are those of the specification
    uint Notify(const QString &, uint, const QString &, const QString &, const QString &body, const QStringList &,
                const QVariantMap &, int)
    {
        m_texts.append(body);
        return static_cast<uint>(m_texts.size());
    }
    void CloseNotification(uint) {}

private:
    static inline const QString SERVICE = QStringLiteral("org.freedesktop.Notifications");

    QStringList m_texts;
    bool m_registered = false;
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
        QApplication::clipboard()->clear();
        OathDatabase database;
        QVERIFY(database.initialize());
        QVERIFY(!database.hasDevice(KEY_ID) || database.removeDevice(KEY_ID));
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
        settings.syncNow();
        const auto restoreSettings = qScopeGuard([&settings] {
            settings.deleteEntry("EnableCredentialsCache");
            settings.syncNow();
        });
        m_daemon.reset();
        m_daemon = std::make_unique<OathDBusService>();
        connectKey({{.name = "GitHub:user", .type = OathType::HOTP}});
        OathDatabase database;
        QVERIFY(database.initialize());
        QTRY_VERIFY(!database.getCredentials(KEY_ID).isEmpty());
        VirtualPcsc::unplug(READER);
        QTRY_VERIFY(!device());

        const QDBusPendingCall reply = QDBusConnection("client").asyncCall(message(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {}));
        QTRY_VERIFY(reply.isFinished());
        QVERIFY2(!reply.isError(), qPrintable(reply.error().message()));
        VirtualPcsc::plugIn(READER, m_key);

        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("755224"));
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
            QTRY_COMPARE(nameOfKey(), ownName);
        }
        const QString name = nameOfKey();
        QVERIFY(!name.isEmpty());

        VirtualPcsc::unplug(READER);
        QTRY_VERIFY(!device());
        connectKey();
        m_daemon.reset();
        m_daemon = std::make_unique<OathDBusService>();
        QTRY_VERIFY(device() && device()->state() == DeviceState::Ready);

        QCOMPARE(nameOfKey(), name);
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
    void testLogsNoSecrets()
    {
        m_daemon.reset();
        const Notifications notifications;
        QVERIFY(notifications.isRegistered());
        const LogCapture log;
        m_daemon = std::make_unique<OathDBusService>();
        connectKey({{.name = "GitHub:user", .type = OathType::HOTP}});

        call(CREDENTIAL_PATH, CREDENTIAL, "CopyToClipboard", {});
        QTRY_VERIFY(!notifications.texts().filter(QStringLiteral("755224")).isEmpty());
        call(CREDENTIAL_PATH, CREDENTIAL, "TypeCode", {true});  // copies the code, because it cannot type it here
        QTRY_COMPARE(QApplication::clipboard()->text(), QStringLiteral("287082"));
        call(DEVICE_PATH, DEVICE, "AddCredential", {"new", "JBSWY3DPEHPK3PXP", "", "", 0, 0, 0, false});
        QTRY_VERIFY(hasObject(QStringLiteral("new")));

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

        const QDBusPendingCall added = QDBusConnection("client").asyncCall(message(
            DEVICE_PATH, DEVICE, "AddCredential", {"GitHub:user", "JBSWY3DPEHPK3PXP", "", "", 0, LONG_PERIOD, 0, false}));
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
        const QSignalSpy generated(service()->getCredentialService(), &CredentialService::codeGenerated);

        for (int i = 1; i <= 2; ++i) {
            call(credentialPath(name), CREDENTIAL, "GenerateCode", {});
            QTRY_COMPARE(generated.count(), i);
        }

        QTEST(static_cast<int>(m_key->commands(0xA2).size()), "calculations");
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
        const QSignalSpy generated(service()->getCredentialService(), &CredentialService::codeGenerated);

        call(credentialPath(name), CREDENTIAL, "GenerateCode", {});

        QTRY_COMPARE(generated.count(), 1);
        const qint64 step = qFromBigEndian<qint64>(m_key->commands(0xA2).constLast().last(8).constData());
        QCOMPARE(generated.first().at(3).toLongLong(), (step + 1) * 2);
    }

private:
    static QString credentialPath(const QString &name)
    {
        return DEVICE_PATH + QStringLiteral("/credentials/") + CredentialIdEncoder::encode(name);
    }

    static bool hasObject(const QString &credentialName)
    {
        return QDBusConnection::sessionBus().objectRegisteredAt(credentialPath(credentialName));
    }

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

    /// @return What the settings show
    static QString nameOfKey()
    {
        const QDBusPendingReply<QDBusVariant> name =
            QDBusConnection("client").asyncCall(message(DEVICE_PATH, PROPERTIES, "Get", {DEVICE, "Name"}));
        return QTest::qWaitFor([&name] { return name.isFinished(); }) ? name.value().variant().toString() : QString();
    }

    void connectKey(const QList<VirtualAccount> &accounts = {{.name = "GitHub:user"}})
    {
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        for (const VirtualAccount &account : accounts) {
            m_key->addAccount(account);
        }
        VirtualPcsc::plugIn(READER, m_key);

        // The daemon has created the object for the credential when it knows what is on the key
        QTRY_VERIFY(device() && hasObject(QString::fromUtf8(accounts.constLast().name)));
        QTRY_COMPARE(device()->state(), DeviceState::Ready);
    }

    [[nodiscard]] OathService *service() const { return m_daemon->findChild<OathService *>(); }
    [[nodiscard]] OathDevice *device() const { return service()->getDevice(KEY_ID); }

    PrivateSession m_session;
    std::shared_ptr<VirtualYubiKey> m_key;
    std::unique_ptr<OathDBusService> m_daemon;
};

QTEST_MAIN(TestOathDBusService)
#include "test_oath_dbus_service.moc"
