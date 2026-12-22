/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QDBusConnection>
#include <QDBusMessage>
#include <QTest>
#include <QTestEventLoop>
#include <QThread>

#include <atomic>
#include <memory>

#include "daemon/storage/secret_storage.h"
#include "helpers/private_session.h"

using namespace YubiKeyOath::Daemon;

namespace {

const QString KEY_ID = QStringLiteral("1234567890abcdef");
const QString PASSWORD = QStringLiteral("a password that does not fit into the string object");
const QString SERVICE = QStringLiteral("org.kde.kwalletd6");
const QString PATH = QStringLiteral("/modules/kwalletd6");
const QString INTERFACE = QStringLiteral("org.kde.KWallet");

} // namespace

/// Stands in for the KWallet service, which also takes its time to open a wallet
class FakeWallet : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KWallet")

public:
    std::atomic<int> timesOpened = 0;
    std::atomic<int> validHandle = 1;  ///< a wallet that was closed gets a new one
    std::atomic<bool> folderExists = false;

public Q_SLOTS:
    bool isEnabled() const { return true; }
    QString localWallet() const { return QStringLiteral("wallet"); }
    int open(const QString &, qlonglong, const QString &)
    {
        QThread::msleep(100);
        ++timesOpened;
        return validHandle;
    }
    bool isOpen(int handle) const { return handle == validHandle; }
    int close(int, bool, const QString &) const { return 0; }
    bool hasFolder(int handle, const QString &, const QString &) const { return handle == validHandle && folderExists; }
    bool createFolder(int handle, const QString &, const QString &)
    {
        folderExists = folderExists || handle == validHandle;
        return handle == validHandle;
    }
    QString readPassword(int handle, const QString &, const QString &, const QString &) const
    {
        return handle == validHandle && folderExists ? PASSWORD : QString();
    }
};

/**
 * @brief Tests SecretStorage with the KWallet library and a stand-in for the KWallet service
 */
class TestSecretStorageWallet : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_session.start());
        m_wallet.moveToThread(&m_walletThread);
        m_walletThread.start();
        QDBusConnection service = QDBusConnection::connectToBus(m_session.busAddress(), "wallet");
        QVERIFY(service.registerObject(PATH, &m_wallet, QDBusConnection::ExportAllSlots));
        QVERIFY(service.registerService(SERVICE));
    }

    void cleanupTestCase()
    {
        m_walletThread.quit();
        m_walletThread.wait();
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
        m_wallet.timesOpened = 0;
        m_wallet.folderExists = false;

        QCOMPARE(storage.loadPasswordSync(KEY_ID).data(), PASSWORD);

        QCOMPARE(m_wallet.timesOpened.load(), 0);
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
        m_wallet.timesOpened = 0;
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
        QCOMPARE(m_wallet.timesOpened.load(), usedBefore ? 2 : 1);
    }

private:
    /// KWallet does this with a wallet that nobody has used for a while
    void closeWallet()
    {
        QTestEventLoop closed;
        QVERIFY(QDBusConnection::sessionBus().connect(SERVICE, PATH, INTERFACE, "walletClosedId", &closed, SLOT(exitLoop())));
        QDBusMessage signal = QDBusMessage::createSignal(PATH, INTERFACE, "walletClosedId");
        signal << m_wallet.validHandle++;
        QVERIFY(QDBusConnection("wallet").send(signal));
        closed.enterLoop(5);
        QVERIFY(!closed.timeout());
        QCoreApplication::processEvents();  // the KWallet library has to notice it as well
    }

    PrivateSession m_session;
    QThread m_walletThread;
    FakeWallet m_wallet;
};

QTEST_GUILESS_MAIN(TestSecretStorageWallet)
#include "test_secret_storage_wallet.moc"
