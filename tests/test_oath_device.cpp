/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QDeadlineTimer>
#include <QFuture>
#include <QMutex>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <QThreadPool>
#include <QtConcurrent>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <stop_token>

#include <winscard.h>

#include "daemon/oath/nitrokey_oath_device.h"
#include "daemon/oath/yubikey_oath_device.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_yubikey.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString DEVICE_ID = QStringLiteral("1234567890ABCDEF");
const QString NAME = QStringLiteral("GitHub:user");

std::unique_ptr<VirtualOathDevice> key;    ///< the key in the virtual reader
std::atomic<int> writes = 0;               ///< PUT commands the key has received
bool listFails = false;                    ///< makes the key unable to tell what is on it
std::function<void()> afterList;           ///< called before the key's answer reaches the code under test
QMutex cardInUse;                          ///< locked by a test while another application uses the card
std::atomic<bool> waitingForCard = false;  ///< the code under test wants to use the card

/// An emulated key that the tests can watch and disturb
template<typename Emulator>
class TestKey : public Emulator
{
public:
    TestKey() : Emulator(DEVICE_ID, Version(5, 4, 3), QStringLiteral("Virtual key")) {}

    QByteArray handleList(const QByteArray &apdu) override
    {
        return answer(Emulator::handleList(apdu));
    }

    QByteArray handleCalculateAll(const QByteArray &apdu) override
    {
        return answer(Emulator::handleCalculateAll(apdu));
    }

    QByteArray handlePut(const QByteArray &apdu) override
    {
        ++writes;
        return Emulator::handlePut(apdu);
    }

    /// Accepts any password: the emulators do not derive the key from it the way real devices do
    QByteArray handleValidate(const QByteArray &) override
    {
        this->m_authenticated = true;
        return this->createSuccessResponse();
    }

private:
    QByteArray answer(const QByteArray &list)
    {
        if (afterList) {
            afterList();
        }
        return listFails ? this->createErrorResponse(0x6F00) : list;
    }
};

} // namespace

// ============================================================================
// Link-time stand-ins for the PC/SC functions that talk to a card
// ============================================================================

extern "C" {

LONG SCardBeginTransaction(SCARDHANDLE)
{
    waitingForCard = true;
    const QMutexLocker waitUntilFree(&cardInUse);
    return SCARD_S_SUCCESS;
}

LONG SCardEndTransaction(SCARDHANDLE, DWORD)
{
    return SCARD_S_SUCCESS;
}

LONG SCardTransmit(SCARDHANDLE, const SCARD_IO_REQUEST *, LPCBYTE command, DWORD commandLength,
                   SCARD_IO_REQUEST *, LPBYTE response, LPDWORD responseLength)
{
    const QByteArray answer = key->processApdu(
        QByteArray(reinterpret_cast<const char *>(command), static_cast<qsizetype>(commandLength)));
    std::ranges::copy(answer, response);
    *responseLength = static_cast<DWORD>(answer.size());
    return SCARD_S_SUCCESS;
}

LONG SCardDisconnect(SCARDHANDLE, DWORD)
{
    return SCARD_S_SUCCESS;
}

} // extern "C"

/**
 * @brief Tests how OathDevice adds and lists credentials
 *
 * Runs the real device, session and protocol code against emulated keys. A YubiKey overwrites a
 * credential of the same name without asking, and the old secret is then lost for good.
 */
class TestOathDevice : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    /// Every test runs for both brands, which list their credentials with different commands
    void initTestCase_data()
    {
        QTest::addColumn<bool>("nitrokey");
        QTest::newRow("YubiKey") << false;
        QTest::newRow("Nitrokey") << true;
    }

    void init()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        writes = 0;
        listFails = false;
        afterList = {};
        waitingForCard = false;
        if (nitrokey) {
            key = std::make_unique<TestKey<VirtualNitrokey>>();
            m_device = std::make_unique<NitrokeyOathDevice>(DEVICE_ID, QStringLiteral("Virtual reader"), 1,
                                                            SCARD_PROTOCOL_T1, QByteArray(), false, 0);
        } else {
            key = std::make_unique<TestKey<VirtualYubiKey>>();
            m_device = std::make_unique<YubiKeyOathDevice>(DEVICE_ID, QStringLiteral("Virtual reader"), 1,
                                                           SCARD_PROTOCOL_T1, QByteArray(), false, 0);
        }
    }

    void cleanup()
    {
        QThreadPool::globalInstance()->waitForDone();  // adding a credential makes the device re-read them
        m_device.reset();
        key.reset();
    }

    void testAddsNewCredential_data()
    {
        QTest::addColumn<QString>("password");
        QTest::newRow("no password") << QString();
        QTest::newRow("password") << QStringLiteral("made up for this test");
    }

    void testAddsNewCredential()
    {
        QFETCH(const QString, password);
        key->setPassword(password);
        m_device->setPassword(password);

        const Result<void> result = m_device->addCredential(credential(), OathDevice::IfExists::Refuse);

        QVERIFY2(result.isSuccess(), qPrintable(result.error()));
        QVERIFY(key->hasCredential(NAME));
    }

    void testRefusesToOverwrite_data()
    {
        QTest::addColumn<QString>("nameOnKey");
        QTest::addColumn<QString>("newName");
        QTest::newRow("same name") << NAME << NAME;
        // Devices store 64 bytes of a name, and "ż" takes two of them
        const QString longName = QStringLiteral("x").repeated(63);
        QTest::newRow("long name cut off") << longName + u'y' << longName + QStringLiteral("yz");
        QTest::newRow("letter cut in half") << longName + QChar(QChar::ReplacementCharacter) << longName + u'ż';
    }

    /// The device has not read the key yet here, so it must not rely on what it remembers
    void testRefusesToOverwrite()
    {
        QFETCH(const QString, nameOnKey);
        QFETCH(const QString, newName);
        putExistingCredentialOnKey(nameOnKey);

        const Result<void> result = m_device->addCredential(credential(newName), OathDevice::IfExists::Refuse);

        QCOMPARE(result.error(), QStringLiteral("Credential with this name already exists on the YubiKey"));
        QCOMPARE(writes.load(), 0);
    }

    void testOverwritesUnlessToldOtherwise()
    {
        putExistingCredentialOnKey();

        QVERIFY(m_device->addCredential(credential()).isSuccess());

        QCOMPARE(writes.load(), 1);
    }

    void testWritesNothingIfExistingNamesAreUnknown()
    {
        putExistingCredentialOnKey();
        listFails = true;

        const Result<void> result = m_device->addCredential(credential(), OathDevice::IfExists::Refuse);

        QCOMPARE(result.error(), QStringLiteral("Could not check whether a credential with this name already exists"));
        QCOMPARE(writes.load(), 0);
    }

    void testMissingPasswordIsExplained()
    {
        key->setPassword(QStringLiteral("not known to the device"));

        const Result<void> result = m_device->addCredential(credential(), OathDevice::IfExists::Refuse);

        QCOMPARE(result.error(), QStringLiteral("Password required but not available"));
    }

    void testConcurrentAddsWriteOnce()
    {
        // Give both calls the time to see that the name is free. Only one of them should get that far.
        afterList = [asked = std::make_shared<QSemaphore>()] {
            asked->release();
            asked->tryAcquire(2, 200);
        };
        const auto add = [this] { return m_device->addCredential(credential(), OathDevice::IfExists::Refuse); };
        const QFuture<Result<void>> first = QtConcurrent::run(add);
        const QFuture<Result<void>> second = QtConcurrent::run(add);

        QVERIFY(first.result().isSuccess() != second.result().isSuccess());
        QCOMPARE(writes.load(), 1);
    }

    void testCanBeCancelledWhileWaitingForCard()
    {
        QMutexLocker otherApplication(&cardInUse);
        std::stop_source source;
        const QFuture<Result<void>> future = QtConcurrent::run([this, cancelled = source.get_token()] {
            return m_device->addCredential(credential(), OathDevice::IfExists::Refuse, cancelled);
        });
        QTRY_VERIFY(waitingForCard);
        source.request_stop();

        otherApplication.unlock();

        QVERIFY(future.result().isError());
        QCOMPARE(writes.load(), 0);
    }

    /// D-Bus requests set the password in one thread while others use it
    void testPasswordCanBeSetDuringOtherRequests()
    {
        const QString password = QStringLiteral("a password that does not fit into the string object");
        putExistingCredentialOnKey();
        key->setPassword(password);
        m_device->setPassword(password);
        QVERIFY(!m_device->fetchCredentialsSync().isEmpty());

        std::atomic<bool> done = false;
        const QFuture<void> setting = QtConcurrent::run([&] {
            while (!done) {
                m_device->setPassword(password);
                QThread::yieldCurrentThread();
            }
        });
        int failed = 0;
        for (const QDeadlineTimer deadline(500); !deadline.hasExpired();) {
            failed += m_device->fetchCredentialsSync().isEmpty() ? 1 : 0;
            for (int i = 0; i < 1000; ++i) {
                failed += m_device->hasPassword() ? 0 : 1;
            }
        }
        done = true;
        QFuture<void>(setting).waitForFinished();

        QCOMPARE(failed, 0);
    }

    /// The daemon answers every D-Bus call on one thread, so listing must not wait for the key
    void testListsCredentialsWhileCardIsInUse()
    {
        putExistingCredentialOnKey();
        m_device->updateCredentialCacheAsync();
        QTRY_COMPARE(m_device->credentials().size(), 1);
        QThreadPool::globalInstance()->waitForDone();
        QMutexLocker otherApplication(&cardInUse);
        waitingForCard = false;
        m_device->updateCredentialCacheAsync();
        QTRY_VERIFY(waitingForCard);

        const QFuture<qsizetype> listed = QtConcurrent::run([this] { return m_device->credentials().size(); });

        const bool answeredInTime = QTest::qWaitFor([&listed] { return listed.isFinished(); }, 1000);
        otherApplication.unlock();
        QVERIFY(answeredInTime);
        QCOMPARE(listed.result(), 1);
    }

private:
    static OathCredentialData credential(const QString &name = NAME)
    {
        OathCredentialData data;
        data.name = name;
        data.secret = QStringLiteral("JBSWY3DPEHPK3PXP");
        return data;
    }

    static void putExistingCredentialOnKey(const QString &name = NAME)
    {
        OathCredential existing;
        existing.originalName = name;
        key->addCredential(existing);
    }

    std::unique_ptr<OathDevice> m_device;
};

QTEST_MAIN(TestOathDevice)
#include "test_oath_device.moc"
