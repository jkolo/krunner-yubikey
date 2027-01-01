/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDBusConnection>
#include <QDBusMessage>
#include <QTest>
#include <QTestEventLoop>

#include <optional>

#include "daemon/storage/secret_storage.h"
#include "fakes/fake_wallet.h"
#include "helpers/private_session.h"

using namespace YubiKeyOath::Daemon;
using Caller = SecretStorage::Caller;

namespace {

const QString KEY_ID = QStringLiteral("1234567890abcdef");
const QString ENTRY = QStringLiteral("yubikey_1234567890abcdef");
const QString PASSWORD = QStringLiteral("a password that does not fit into the string object");

QString resultOf(QFuture<SecureMemory::SecureString> secret)
{
    return QTest::qWaitFor([&secret] { return secret.isFinished(); }) ? secret.takeResult().data() : QStringLiteral("no answer");
}

QString resultOf(QFuture<std::optional<SecureMemory::SecureString>> secret)
{
    if (!QTest::qWaitFor([&secret] { return secret.isFinished(); })) {
        return QStringLiteral("no answer");
    }
    const std::optional<SecureMemory::SecureString> token = secret.takeResult();
    return token ? token->data() : QStringLiteral("closed");
}

QString load(SecretStorage &storage, const QString &keyId = KEY_ID, Caller caller = Caller::User)
{
    return resultOf(storage.loadPassword(keyId, caller));
}

bool save(SecretStorage &storage, const QString &keyId, const QString &password)
{
    const QFuture<bool> saved = storage.savePassword(keyId, password, Caller::User);
    return QTest::qWaitFor([&saved] { return saved.isFinished(); }) && saved.result();
}

} // namespace

/**
 * @brief Tests SecretStorage with the KWallet library and a stand-in for the KWallet service
 */
class TestSecretStorage : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_session.start());
        m_wallet = m_session.offer<FakeWallet>();
        QVERIFY(m_wallet);
        m_wallet->msToOpen = 100;
    }

    void init()
    {
        m_wallet->clear();
        m_wallet->setPassword(ENTRY, PASSWORD);
        m_wallet->timesOpened = 0;
    }

    void testKeepsPasswordOfEachKey()
    {
        const QString otherId = QStringLiteral("00000000218a715f");
        const QString other = QStringLiteral("pąśswörd 😀");
        SecretStorage storage;

        QVERIFY(save(storage, otherId, other));

        // Older versions have written these entries, and the user can go back to them
        QCOMPARE(m_wallet->password("yubikey_00000000218a715f"), other);
        QCOMPARE(load(storage, otherId), other);
        QCOMPARE(load(storage), PASSWORD);

        storage.removePassword(otherId, Caller::User);

        QCOMPARE(load(storage, otherId), QString());
        QCOMPARE(load(storage), PASSWORD);
    }

    void testKeepsRestoreToken()
    {
        SecretStorage storage;
        QCOMPARE(resultOf(storage.loadRestoreToken(Caller::User)), QString());

        storage.saveRestoreToken("token", Caller::User);

        QCOMPARE(resultOf(storage.loadRestoreToken(Caller::User)), QStringLiteral("token"));
        QCOMPARE(m_wallet->password("yubikey_portal_restore_token"), QStringLiteral("token"));

        storage.saveRestoreToken(QString(), Caller::User);

        QCOMPARE(resultOf(storage.loadRestoreToken(Caller::User)), QString());
        QCOMPARE(m_wallet->password("yubikey_portal_restore_token"), QString());
    }

    void testOpensWalletOnce()
    {
        SecretStorage storage;

        const QFuture<SecureMemory::SecureString> first = storage.loadPassword(KEY_ID, Caller::Daemon);
        const QFuture<SecureMemory::SecureString> second = storage.loadPassword(KEY_ID, Caller::User);

        QCOMPARE(resultOf(first), PASSWORD);
        QCOMPARE(resultOf(second), PASSWORD);
        QCOMPARE(m_wallet->timesOpened.load(), 1);
    }

    /// KWallet closes a wallet that nobody has used for a while. The user has never refused anything then.
    void testOpensClosedWalletAgain()
    {
        SecretStorage storage;
        QCOMPARE(load(storage), PASSWORD);
        closeWallet();

        QCOMPARE(load(storage, KEY_ID, Caller::Daemon), PASSWORD);

        QCOMPARE(m_wallet->timesOpened.load(), 2);
    }

    /// The user can remove the folder in the wallet manager
    void testKeepsWalletOpenWithoutFolder()
    {
        SecretStorage storage;
        QCOMPARE(load(storage), PASSWORD);
        m_wallet->clear();

        QCOMPARE(load(storage), QString());
        QVERIFY(save(storage, KEY_ID, PASSWORD));

        QCOMPARE(load(storage), PASSWORD);
        QCOMPARE(m_wallet->timesOpened.load(), 1);
    }

    /// The user closes the window that asks for the password of the wallet, and opens the wallet later
    void testDoesWithoutWallet()
    {
        SecretStorage storage;
        m_wallet->stayClosed();
        QCOMPARE(load(storage, KEY_ID, Caller::Daemon), QString());
        QCOMPARE(m_wallet->timesOpened.load(), 1);

        QCOMPARE(load(storage, KEY_ID, Caller::Daemon), QString());
        QCOMPARE(m_wallet->timesOpened.load(), 1);  // the user has said no already
        QVERIFY(!save(storage, KEY_ID, "other"));
        QCOMPARE(m_wallet->timesOpened.load(), 2);  // but this is what the user wants

        m_wallet->openForOthers();
        QCOMPARE(load(storage, KEY_ID, Caller::Daemon), PASSWORD);
    }

    void testRemovesPasswordLater_data()
    {
        QTest::addColumn<bool>("isSavedAgain");
        QTest::newRow("forgotten") << false;
        QTest::newRow("forgotten and entered again") << true;
    }

    /// The user can refuse to open the wallet for the next password as well
    void testRemovesPasswordAfterAnotherRefusal()
    {
        SecretStorage storage;
        m_wallet->stayClosed();
        storage.removePassword(KEY_ID, Caller::User);
        QVERIFY(!save(storage, KEY_ID, "other"));

        m_wallet->openForOthers();

        QCOMPARE(load(storage, KEY_ID, Caller::Daemon), QString());
        QCOMPARE(m_wallet->password(ENTRY), QString());
    }

    /// The wallet may be closed when the user forgets a key
    void testRemovesPasswordLater()
    {
        QFETCH(const bool, isSavedAgain);
        SecretStorage storage;
        m_wallet->stayClosed();
        storage.removePassword(KEY_ID, Caller::User);
        QCOMPARE(load(storage), QString());
        QCOMPARE(m_wallet->password(ENTRY), PASSWORD);

        m_wallet->openForOthers();
        if (isSavedAgain) {
            QVERIFY(save(storage, KEY_ID, "other"));
        }

        QCOMPARE(load(storage), isSavedAgain ? QStringLiteral("other") : QString());
        QCOMPARE(m_wallet->password(ENTRY), isSavedAgain ? QStringLiteral("other") : QString());
    }

    void testStoresEverythingBeforeTheEnd()
    {
        {
            SecretStorage storage;
            storage.removePassword(KEY_ID, Caller::User);
            storage.saveRestoreToken("token", Caller::User);
        }

        QCOMPARE(m_wallet->password(ENTRY), QString());
        QCOMPARE(m_wallet->password("yubikey_portal_restore_token"), QStringLiteral("token"));
    }

private:
    void closeWallet()
    {
        QTestEventLoop closed;
        QVERIFY(QDBusConnection::sessionBus().connect(FakeWallet::SERVICE, FakeWallet::PATH, FakeWallet::INTERFACE,
                                                      "walletClosedId", &closed, SLOT(exitLoop())));
        QDBusMessage signal = QDBusMessage::createSignal(FakeWallet::PATH, FakeWallet::INTERFACE, "walletClosedId");
        signal << m_wallet->validHandle++;
        QVERIFY(QDBusConnection(FakeWallet::SERVICE).send(signal));
        closed.enterLoop(5);
        QVERIFY(!closed.timeout());
    }

    PrivateSession m_session;
    FakeWallet *m_wallet = nullptr;
};

QTEST_GUILESS_MAIN(TestSecretStorage)
#include "test_secret_storage.moc"
