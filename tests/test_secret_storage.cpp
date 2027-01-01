/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDBusConnection>
#include <QDBusMessage>
#include <QTest>
#include <QTestEventLoop>
#include <QThread>

#include <memory>

#include "daemon/storage/secret_storage.h"
#include "fakes/fake_wallet.h"
#include "helpers/private_session.h"

using namespace YubiKeyOath::Daemon;

namespace {

const QString KEY_ID = QStringLiteral("1234567890abcdef");
const QString PASSWORD = QStringLiteral("a password that does not fit into the string object");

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
        m_wallet->setPassword("yubikey_1234567890abcdef", PASSWORD);
    }

    void testKeepsPasswordOfEachKey()
    {
        const QString other = QStringLiteral("pąśswörd 😀");
        SecretStorage storage;

        QVERIFY(storage.savePassword(other, "00000000218a715f"));

        // Older versions have written these entries, and the user can go back to them
        QCOMPARE(m_wallet->password("yubikey_00000000218a715f"), other);
        QCOMPARE(storage.loadPasswordSync("00000000218a715f").data(), other);
        QCOMPARE(storage.loadPasswordSync(KEY_ID).data(), PASSWORD);

        QVERIFY(storage.removePassword("00000000218a715f"));

        QCOMPARE(storage.loadPasswordSync("00000000218a715f").data(), QString());
        QCOMPARE(storage.loadPasswordSync(KEY_ID).data(), PASSWORD);
        QVERIFY(!storage.removePassword("00000000218a715f"));
    }

    void testKeepsRestoreToken()
    {
        SecretStorage storage;
        QCOMPARE(restoreToken(storage), QString());

        storage.saveRestoreToken("token");

        QCOMPARE(restoreToken(storage), QStringLiteral("token"));
        QCOMPARE(m_wallet->password("yubikey_portal_restore_token"), QStringLiteral("token"));

        storage.saveRestoreToken(QString());

        QCOMPARE(restoreToken(storage), QString());
        QCOMPARE(m_wallet->password("yubikey_portal_restore_token"), QString());
    }

    /// The KWallet library notices a closed wallet only in a thread with an event loop, which a worker does not have
    void testOpensClosedWalletAgain_data()
    {
        QTest::addColumn<bool>("openedByWorker");
        QTest::newRow("opened by the GUI thread") << false;
        QTest::newRow("opened by a worker") << true;
    }

    void testOpensClosedWalletAgain()
    {
        QFETCH(const bool, openedByWorker);
        SecretStorage storage;
        QString password;
        const auto load = [&storage, &password] { password = storage.loadPasswordSync(KEY_ID).data(); };
        if (openedByWorker) {
            const std::unique_ptr<QThread> worker(QThread::create(load));
            worker->start();
            QVERIFY(worker->wait());
        } else {
            load();
        }
        QCOMPARE(password, PASSWORD);
        closeWallet();

        load();

        QCOMPARE(password, PASSWORD);
    }

    /// The user can remove the folder in the wallet manager
    void testKeepsWalletOpenWithoutFolder()
    {
        SecretStorage storage;
        QCOMPARE(storage.loadPasswordSync(KEY_ID).data(), PASSWORD);
        m_wallet->timesOpened = 0;
        m_wallet->clear();

        QVERIFY(storage.loadPasswordSync(KEY_ID).isEmpty());
        QVERIFY(storage.savePassword(PASSWORD, KEY_ID));

        QCOMPARE(storage.loadPasswordSync(KEY_ID).data(), PASSWORD);
        QCOMPARE(m_wallet->timesOpened.load(), 0);
    }

    /// The user closes the window that asks for the password of the wallet, and opens the wallet later
    void testDoesWithoutWallet()
    {
        SecretStorage storage;
        m_wallet->validHandle = -1;

        QVERIFY(storage.loadPasswordSync(KEY_ID).isEmpty());
        QVERIFY(!storage.savePassword(PASSWORD, KEY_ID));

        m_wallet->validHandle = 1;
        QCOMPARE(storage.loadPasswordSync(KEY_ID).data(), PASSWORD);
    }

    /// When a key with a password appears, a worker loads the password while the GUI thread checks whether there is one
    void testThreadsOpenWalletOnce_data()
    {
        QTest::addColumn<bool>("usedBefore");
        QTest::newRow("first use") << false;
        QTest::newRow("KWallet has closed the wallet") << true;
    }

    void testThreadsOpenWalletOnce()
    {
        QFETCH(const bool, usedBefore);
        SecretStorage storage;
        m_wallet->timesOpened = 0;
        if (usedBefore) {
            QCOMPARE(storage.loadPasswordSync(KEY_ID).data(), PASSWORD);
            closeWallet();
        }

        QString loadedByWorker;
        const std::unique_ptr<QThread> worker(
            QThread::create([&] { loadedByWorker = storage.loadPasswordSync(KEY_ID).data(); }));
        worker->start();
        const QString loaded = storage.loadPasswordSync(KEY_ID).data();
        QVERIFY(worker->wait());

        QCOMPARE(loaded, PASSWORD);
        QCOMPARE(loadedByWorker, PASSWORD);
        QCOMPARE(m_wallet->timesOpened.load(), usedBefore ? 2 : 1);
    }

private:
    /// Waits as the daemon does. takeResult() would not wait for its turn, but load the token in this thread at once.
    static QString restoreToken(SecretStorage &storage)
    {
        QFuture<SecureMemory::SecureString> token = storage.loadRestoreToken();
        return QTest::qWaitFor([&token] { return token.isFinished(); }) ? token.takeResult().data() : QStringLiteral("no answer");
    }

    /// KWallet does this with a wallet that nobody has used for a while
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
        QCoreApplication::processEvents();  // the KWallet library has to notice it as well
    }

    PrivateSession m_session;
    FakeWallet *m_wallet = nullptr;
};

QTEST_GUILESS_MAIN(TestSecretStorage)
#include "test_secret_storage.moc"
