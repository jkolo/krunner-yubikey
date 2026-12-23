/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QScopeGuard>
#include <QTest>

#include <memory>

#include "daemon/oath/oath_device.h"
#include "daemon/storage/oath_database.h"
#include "helpers/daemon_test.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString PASSWORD = QStringLiteral("password");
const QByteArray CALCULATE_ALL = QByteArray::fromHex("00a40001");

} // namespace

/// What the daemon knows about the password of a key, and what it tells when something goes wrong with it
class TestPassword : public DaemonTest
{
    Q_OBJECT

private Q_SLOTS:
    void testFollowsOtherPrograms_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("after");
        QTest::addColumn<bool>("away");
        for (const bool away : {false, true}) {
            const char *const when = away ? "while the key was away" : "while it was plugged in";
            QTest::addRow("set %s", when) << QString() << QStringLiteral("other") << away;
            QTest::addRow("changed %s", when) << PASSWORD << QStringLiteral("other") << away;
            QTest::addRow("removed %s", when) << PASSWORD << QString() << away;
        }
    }

    /// The user can also change the password with ykman, for example
    void testFollowsOtherPrograms()
    {
        QFETCH(const QString, before);
        QFETCH(const QString, after);
        QFETCH(const bool, away);
        connectKey({ACCOUNT}, before);
        QCOMPARE(requiresPassword(), !before.isEmpty());
        QCOMPARE(hasValidPassword(), true);

        if (away) {
            unplugKey();
        }
        m_key->setPassword(after);
        if (away) {
            plugInKey();
            QTRY_VERIFY(isReady());
        }
        copyCode();

        QTRY_COMPARE(requiresPassword(), !after.isEmpty());
        QTRY_COMPARE(hasValidPassword(), after.isEmpty());
        if (after.isEmpty()) {
            QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
        }
    }

    void testKnowsPasswordOfNewKey_data()
    {
        QTest::addColumn<QString>("password");
        QTest::addColumn<QString>("inWallet");
        QTest::addColumn<bool>("isValid");
        QTest::newRow("none") << QString() << QString() << true;
        QTest::newRow("in the wallet") << PASSWORD << PASSWORD << true;
        QTest::newRow("not in the wallet") << PASSWORD << QString() << false;
        QTest::newRow("another one in the wallet") << PASSWORD << QStringLiteral("other") << false;
        QTest::newRow("only in the wallet") << QString() << PASSWORD << true;
    }

    /// KRunner and the settings offer to enter the password if there is no valid one
    void testKnowsPasswordOfNewKey()
    {
        QFETCH(const QString, password);
        QFETCH(const QString, inWallet);
        QFETCH(const bool, isValid);
        if (!inWallet.isEmpty()) {
            m_wallet->setPassword(WALLET_ENTRY, inWallet);
        }

        connectUnknownKey(password);

        QCOMPARE(requiresPassword(), !password.isEmpty());
        QCOMPARE(hasValidPassword(), isValid);
        QTRY_COMPARE(hasObject(ACCOUNT_NAME), isValid);
    }

    void testSavesPassword_data()
    {
        QTest::addColumn<QString>("password");
        QTest::addColumn<QString>("entered");
        QTest::addColumn<bool>("hasAccounts");
        QTest::addColumn<QString>("error");
        for (const bool hasAccounts : {true, false}) {
            const char *const key = hasAccounts ? "" : ", no accounts";
            QTest::addRow("right%s", key) << PASSWORD << PASSWORD << hasAccounts << QString();
            QTest::addRow("wrong%s", key) << PASSWORD << QStringLiteral("other") << hasAccounts << QStringLiteral("WrongPassword");
            QTest::addRow("not needed%s", key) << QString() << PASSWORD << hasAccounts << QString();
        }
    }

    void testSavesPassword()
    {
        QFETCH(const QString, password);
        QFETCH(const QString, entered);
        QFETCH(const bool, hasAccounts);
        QFETCH(const QString, error);
        connectUnknownKey(password, hasAccounts ? QList{ACCOUNT} : QList<VirtualAccount>());

        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {entered});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), error);
        QTRY_COMPARE(hasValidPassword(), error.isEmpty());
        QCOMPARE(requiresPassword(), !password.isEmpty());
        QCOMPARE(m_wallet->password(WALLET_ENTRY), error.isEmpty() ? password : QString());
        if (hasAccounts && error.isEmpty()) {
            QTRY_VERIFY(hasObject(ACCOUNT_NAME));
        }
    }

    void testKeepsRightPassword()
    {
        connectKey({ACCOUNT}, PASSWORD);

        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {"other"});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QStringLiteral("WrongPassword"));
        QCOMPARE(hasValidPassword(), true);
        copyCode();
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    void testChangesPassword_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("entered");
        QTest::addColumn<QString>("after");
        QTest::addColumn<QString>("error");
        const QString other = QStringLiteral("other");
        QTest::newRow("set") << QString() << QString() << other << QString();
        QTest::newRow("changed") << PASSWORD << PASSWORD << other << QString();
        QTest::newRow("removed") << PASSWORD << PASSWORD << QString() << QString();
        QTest::newRow("changed with the wrong one") << PASSWORD << other << other << QStringLiteral("WrongPassword");
        QTest::newRow("removed with the wrong one") << PASSWORD << other << QString() << QStringLiteral("WrongPassword");
        QTest::newRow("changed without the old one") << PASSWORD << QString() << other << QStringLiteral("PasswordRequired");
    }

    void testChangesPassword()
    {
        QFETCH(const QString, before);
        QFETCH(const QString, entered);
        QFETCH(const QString, after);
        QFETCH(const QString, error);
        connectKey({ACCOUNT}, before);

        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE, "ChangePassword", {entered, after});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), error);
        const QString password = error.isEmpty() ? after : before;
        QVERIFY(m_key->hasPassword(password));
        QTRY_COMPARE(m_wallet->password(WALLET_ENTRY), password);
        QTRY_COMPARE(requiresPassword(), !password.isEmpty());
        QCOMPARE(hasValidPassword(), true);
        copyCode();
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    void testWorksWithoutWallet_data()
    {
        QTest::addColumn<QString>("interface");
        QTest::addColumn<QString>("method");
        QTest::addColumn<QVariantList>("arguments");
        QTest::newRow("save") << DEVICE_SESSION << "SavePassword" << QVariantList{PASSWORD};
        QTest::newRow("change") << DEVICE << "ChangePassword" << QVariantList{PASSWORD, "other"};
    }

    /// Users can switch KWallet off or refuse to open it. Then they have to enter the password every time.
    void testWorksWithoutWallet()
    {
        QFETCH(const QString, interface);
        QFETCH(const QString, method);
        QFETCH(const QVariantList, arguments);
        const int handle = m_wallet->validHandle;
        const auto openWallet = qScopeGuard([this, handle] { m_wallet->validHandle = handle; });
        m_wallet->validHandle = -1;
        connectUnknownKey(PASSWORD);
        QCOMPARE(hasValidPassword(), false);

        const QDBusPendingCall reply = call(DEVICE_PATH, interface, method, arguments);

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QStringLiteral("PasswordNotSaved"));
        QTRY_COMPARE(hasValidPassword(), true);
        QTRY_VERIFY(hasObject(ACCOUNT_NAME));
        copyCode();
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    void testKeepsPasswordEnteredMeanwhile_data()
    {
        QTest::addColumn<QString>("inWallet");
        QTest::addColumn<QString>("interface");
        QTest::addColumn<QString>("method");
        QTest::addColumn<QVariantList>("arguments");
        QTest::addColumn<quint8>("lastCommand");
        QTest::addColumn<QString>("password");
        QTest::newRow("saved") << "outdated" << DEVICE_SESSION << "SavePassword" << QVariantList{PASSWORD}
                               << quint8{0xA3} << PASSWORD;
        QTest::newRow("changed") << PASSWORD << DEVICE << "ChangePassword" << QVariantList{PASSWORD, "new"}
                                 << quint8{0x03} << "new";
    }

    /// KWallet can wait long for its own password. What the user enters for the key in the meantime is newer.
    void testKeepsPasswordEnteredMeanwhile()
    {
        QFETCH(const QString, interface);
        QFETCH(const QString, method);
        QFETCH(const QVariantList, arguments);
        QFETCH(const quint8, lastCommand);
        QFETCH(const QString, password);
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->setPassword(PASSWORD);
        m_key->addAccount(ACCOUNT);
        QFETCH(const QString, inWallet);
        m_wallet->setPassword(WALLET_ENTRY, inWallet);
        m_wallet->lock();
        plugInKey();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(DEVICE_PATH));
        QTRY_COMPARE(state(), DeviceState::Authenticating);

        const QDBusPendingCall reply = call(DEVICE_PATH, interface, method, arguments);
        QTRY_VERIFY(!m_key->commands(lastCommand).isEmpty());
        m_wallet->unlock();

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QString());
        QTRY_VERIFY(hasObject(ACCOUNT_NAME));
        QCOMPARE(hasValidPassword(), true);
        QCOMPARE(m_wallet->password(WALLET_ENTRY), password);
        copyCode();
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

    void testSaysThatNitrokeyHasNoPasswords()
    {
        VirtualPcsc::plugIn(NITROKEY_READER, std::make_shared<VirtualNitrokey>(KEY_ID));
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(NITROKEY_PATH));

        const QDBusPendingCall reply = call(NITROKEY_PATH, DEVICE, "ChangePassword", {"", PASSWORD});

        QTRY_VERIFY(reply.isFinished());
        QCOMPARE(errorOf(reply), QStringLiteral("NotSupported"));
    }

    void testDeletesLastAccount_data()
    {
        QTest::addColumn<QString>("password");
        QTest::newRow("no password") << QString();
        QTest::newRow("password") << PASSWORD;
    }

    /// An empty list must not be taken for a wrong password
    void testDeletesLastAccount()
    {
        QFETCH(const QString, password);
        connectKey({ACCOUNT}, password);
        HeldAnswers list(CALCULATE_ALL);
        call(ACCOUNT_PATH, CREDENTIAL, "Delete", {});
        QTRY_COMPARE(list.count(), 1);
        QTest::qWait(50);  // until the daemon knows that the account was deleted

        list.release();

        QTRY_VERIFY(!hasObject(ACCOUNT_NAME));
        QCOMPARE(hasValidPassword(), true);
    }

    void testTellsWhenListCannotBeRead_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::newRow("error") << QByteArray::fromHex("6f00");
        QTest::newRow("cut off") << QByteArray::fromHex("710a9000");
    }

    /// A key that does not answer is not an empty key
    void testTellsWhenListCannotBeRead()
    {
        QFETCH(const QByteArray, answer);
        changeSettings([](OathSettings &settings) { settings.setEnableCredentialsCache(true); });
        connectKey({ACCOUNT}, PASSWORD);
        OathDatabase database;
        QVERIFY(database.initialize());
        QTRY_VERIFY(!database.getCredentials(KEY_ID).isEmpty());
        unplugKey();
        VirtualPcsc::setAnswerHook([answer](const QByteArray &command, QByteArray &answerOfKey) {
            if (command.startsWith(CALCULATE_ALL)) {
                answerOfKey = answer;
            }
        });

        plugInKey();

        QTRY_COMPARE(state(), DeviceState::Error);
        QVERIFY(!property(DEVICE_SESSION, "StateMessage").toString().isEmpty());
        QCOMPARE(hasValidPassword(), true);
        QVERIFY(!database.getCredentials(KEY_ID).isEmpty());

        VirtualPcsc::setAnswerHook({});
        const QDBusPendingCall reply = call(DEVICE_PATH, DEVICE_SESSION, "SavePassword", {PASSWORD});  // reads the list again
        QTRY_VERIFY(reply.isFinished());
        QTRY_COMPARE(state(), DeviceState::Ready);
        QCOMPARE(property(DEVICE_SESSION, "StateMessage").toString(), QString());
    }

    /// Another program that uses the key does not make the password wrong
    void testWaitsForOtherProgram()
    {
        connectKey({ACCOUNT}, PASSWORD);
        VirtualPcsc::setCardsInUse(true);
        const auto freeCards = qScopeGuard([] { VirtualPcsc::setCardsInUse(false); });

        copyCode();

        QTRY_VERIFY(VirtualPcsc::isCardAwaited());
        QTest::qWait(100);  // in which nothing must happen
        QCOMPARE(state(), DeviceState::Ready);
        QCOMPARE(hasValidPassword(), true);
        VirtualPcsc::setCardsInUse(false);
        QTRY_COMPARE(QApplication::clipboard()->text(), FIRST_CODE);
    }

private:
    static inline const VirtualAccount ACCOUNT = {.name = "GitHub:user", .type = OathType::HOTP};
    static inline const QString ACCOUNT_NAME = QString::fromUtf8(ACCOUNT.name);
    static inline const QString ACCOUNT_PATH = credentialPath(ACCOUNT_NAME);
    static inline const QString FIRST_CODE = QStringLiteral("755224");  // RFC 4226, appendix D
    static inline const QString WALLET_ENTRY = QStringLiteral("yubikey_") + KEY_ID;

    /// Plugs in a key without telling KWallet its password
    void connectUnknownKey(const QString &password, const QList<VirtualAccount> &accounts = {ACCOUNT})
    {
        m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key->setPassword(password);
        for (const VirtualAccount &account : accounts) {
            m_key->addAccount(account);
        }
        plugInKey();
        QTRY_VERIFY(isReady());
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(DEVICE_PATH));
    }

    static void copyCode() { call(ACCOUNT_PATH, CREDENTIAL, "CopyToClipboard", {}); }

    static bool requiresPassword() { return property(DEVICE, "RequiresPassword").toBool(); }
    static bool hasValidPassword() { return property(DEVICE_SESSION, "HasValidPassword").toBool(); }
    /// @return The last part of the name of the error, and nothing if the call has succeeded
    static QString errorOf(const QDBusPendingCall &reply)
    {
        if (!reply.isError()) {
            return reply.reply().arguments().value(0).toBool() ? QString() : QStringLiteral("no reason");
        }
        return reply.error().name().section(QLatin1Char('.'), -1);
    }
};

QTEST_MAIN(TestPassword)
#include "test_password.moc"
