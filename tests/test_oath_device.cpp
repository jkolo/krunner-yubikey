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

std::unique_ptr<VirtualOathDevice> key;             ///< the key in the virtual reader
std::function<void(QByteArray &answer)> afterList;  ///< called before the code under test learns what is on the key
QMutex cardInUse;                                   ///< locked by a test while another application uses the card
std::atomic<bool> waitingForCard = false;           ///< the code under test wants to use the card

qsizetype writes()
{
    return key->commands(0x01).size();
}

/// Accepts every password, but cannot prove that it knows it
class ImpostorKey : public VirtualYubiKey
{
public:
    explicit ImpostorKey(const QByteArray &proof) : VirtualYubiKey(DEVICE_ID), m_proof(proof)
    {
        setPassword(QStringLiteral("unknown"));
    }

protected:
    QByteArray execute(const Command &command) override
    {
        return command.instruction == 0xA3 ? m_proof + QByteArray::fromHex("9000") : VirtualYubiKey::execute(command);
    }

private:
    const QByteArray m_proof;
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
    const QByteArray apdu(reinterpret_cast<const char *>(command), static_cast<qsizetype>(commandLength));
    QByteArray answer = key->processApdu(apdu);
    const bool isList = apdu.startsWith(QByteArray::fromHex("00a100")) || apdu.startsWith(QByteArray::fromHex("00a400"));
    if (isList && afterList) {
        afterList(answer);
    }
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
    /// Every test runs for all kinds of keys, which list their credentials with different commands
    void initTestCase_data()
    {
        QTest::addColumn<bool>("nitrokey");
        QTest::addColumn<Version>("version");  // of the OATH application
        QTest::addColumn<QString>("password");
        QTest::newRow("YubiKey") << false << Version(5, 4, 3) << QString();
        QTest::newRow("YubiKey with password") << false << Version(5, 4, 3)
                                               << QStringLiteral("too long to fit into the string object");
        // Nitrokeys know no passwords
        QTest::newRow("Nitrokey") << true << Version(4, 13, 0) << QString();
        QTest::newRow("Nitrokey with firmware 1.4") << true << Version(4, 10, 0) << QString();
    }

    void init()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        QFETCH_GLOBAL(const Version, version);
        QFETCH_GLOBAL(const QString, password);
        afterList = {};
        waitingForCard = false;
        if (nitrokey) {
            key = std::make_unique<VirtualNitrokey>(DEVICE_ID, version);
            m_device = std::make_unique<NitrokeyOathDevice>(DEVICE_ID, QStringLiteral("Virtual reader"), 1,
                                                            SCARD_PROTOCOL_T1, QByteArray(), false, 0);
        } else {
            auto yubiKey = std::make_unique<VirtualYubiKey>(DEVICE_ID, version);
            yubiKey->setPassword(password);
            key = std::move(yubiKey);
            m_device = std::make_unique<YubiKeyOathDevice>(DEVICE_ID, QStringLiteral("Virtual reader"), 1,
                                                           SCARD_PROTOCOL_T1, QByteArray(), !password.isEmpty(), 0);
            m_device->setPassword(password);
        }
    }

    void cleanup()
    {
        QThreadPool::globalInstance()->waitForDone();  // adding a credential makes the device re-read them
        m_device.reset();
        key.reset();
    }

    void testAddsNewCredential()
    {
        const Result<void> result = m_device->addCredential(credential(), OathDevice::IfExists::Refuse);

        QVERIFY2(result.isSuccess(), qPrintable(result.error()));
        QVERIFY(key->account(NAME.toUtf8()));
    }

    void testRefusesToOverwrite_data()
    {
        QTest::addColumn<QByteArray>("nameOnKey");
        QTest::addColumn<QString>("newName");
        QTest::newRow("same name") << NAME.toUtf8() << NAME;
        // Devices store 64 bytes of a name, and "ż" takes two of them
        const QByteArray longName = QByteArrayLiteral("x").repeated(63);
        QTest::newRow("long name cut off") << longName + 'y' << QString::fromUtf8(longName + "yz");
        QTest::newRow("letter cut in half") << longName + QByteArrayView("ż").first(1) << QString::fromUtf8(longName + "ż");
    }

    /// The device has not read the key yet here, so it must not rely on what it remembers
    void testRefusesToOverwrite()
    {
        QFETCH(const QByteArray, nameOnKey);
        QFETCH(const QString, newName);
        key->addAccount({.name = nameOnKey});

        const Result<void> result = m_device->addCredential(credential(newName), OathDevice::IfExists::Refuse);

        QCOMPARE(result.error(), QStringLiteral("Credential with this name already exists on the YubiKey"));
        QCOMPARE(writes(), 0);
    }

    void testOverwritesUnlessToldOtherwise()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        QFETCH_GLOBAL(const Version, version);
        const bool refuses = nitrokey && version >= Version(4, 13, 0);
        putExistingCredentialOnKey();

        QCOMPARE(m_device->addCredential(credential()).isSuccess(), !refuses);

        QCOMPARE(writes(), 1);
    }

    void testWritesNothingIfExistingNamesAreUnknown()
    {
        putExistingCredentialOnKey();
        afterList = [](QByteArray &answer) { answer = QByteArray::fromHex("6f00"); };

        const Result<void> result = m_device->addCredential(credential(), OathDevice::IfExists::Refuse);

        QCOMPARE(result.error(), QStringLiteral("Could not check whether a credential with this name already exists"));
        QCOMPARE(writes(), 0);
    }

    void testMissingPasswordIsExplained()
    {
        if (!m_device->hasPassword()) {
            QSKIP("only for keys with a password");
        }
        m_device->setPassword(QString());

        const Result<void> result = m_device->addCredential(credential(), OathDevice::IfExists::Refuse);

        QCOMPARE(result.error(), QStringLiteral("Password required but not available"));
    }

    void testConcurrentAddsWriteOnce()
    {
        // Give both calls the time to see that the name is free. Only one of them should get that far.
        afterList = [asked = std::make_shared<QSemaphore>()](QByteArray &) {
            asked->release();
            asked->tryAcquire(2, 200);
        };
        const auto add = [this] { return m_device->addCredential(credential(), OathDevice::IfExists::Refuse); };
        const QFuture<Result<void>> first = QtConcurrent::run(add);
        const QFuture<Result<void>> second = QtConcurrent::run(add);

        QVERIFY(first.result().isSuccess() != second.result().isSuccess());
        QCOMPARE(writes(), 1);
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
        QCOMPARE(writes(), 0);
    }

    void testKeyMustKnowThePassword_data()
    {
        QTest::addColumn<QByteArray>("proof");
        QTest::newRow("wrong proof") << QByteArray::fromHex("7514") + QByteArray(20, 'x');
        QTest::newRow("no proof") << QByteArray();
    }

    /// Otherwise somebody could swap the key for one that accepts every password
    void testKeyMustKnowThePassword()
    {
        QFETCH_GLOBAL(const QString, password);
        if (password.isEmpty()) {
            QSKIP("only for keys with a password");
        }
        QFETCH(const QByteArray, proof);
        key = std::make_unique<ImpostorKey>(proof);
        m_device->setPassword(QString());

        QVERIFY(m_device->authenticateWithPassword(password).isError());
        QVERIFY(!m_device->hasPassword());
    }

    /// D-Bus requests set the password in one thread while others use it
    void testPasswordCanBeSetDuringOtherRequests()
    {
        QFETCH_GLOBAL(const QString, password);
        if (password.isEmpty()) {
            QSKIP("only for keys with a password");
        }
        putExistingCredentialOnKey();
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

    /// An answer holds 256 bytes at most, and the key keeps the rest until it is asked for it
    void testListsMoreThanOneAnswerHolds()
    {
        QStringList names;
        for (int i = 0; i < 10; ++i) {
            names.append(QStringLiteral("Issuer %1:").arg(i) + QString(50, QLatin1Char('x')));
            key->addAccount({.name = names.last().toUtf8()});
        }

        QCOMPARE(listedNames(), names);
    }

    /// Nitrokeys also list saved passwords and other entries that give no codes
    void testListsOnlyAccountsWithCodes()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        if (!nitrokey) {
            QSKIP("YubiKeys have no other entries");
        }
        key->addAccount({.name = "TOTP"});
        key->addAccount({.name = "HOTP", .type = OathType::HOTP});
        for (const int kind : {0x3, 0x4, 0xF}) {
            key->addAccount({.name = "kind " + QByteArray::number(kind), .type = static_cast<OathType>(kind)});
        }

        QCOMPARE(listedNames(), QStringList({QStringLiteral("TOTP"), QStringLiteral("HOTP")}));
    }

    /// The first codes of the example in RFC 4226, appendix D. The key counts them itself.
    void testCalculatesHotpCodes()
    {
        key->addAccount({.name = NAME.toUtf8(), .type = OathType::HOTP});
        readAccounts();

        QCOMPARE(code(), QStringLiteral("755224"));
        QCOMPARE(code(), QStringLiteral("287082"));
    }

    /// Keys that calculate codes while they list their accounts do it for periods of 30 seconds
    void testListsNoCodesForOtherPeriods()
    {
        key->addAccount({.name = "60/" + NAME.toUtf8()});

        const QList<OathCredential> accounts = m_device->fetchCredentialsSync();

        QCOMPARE(accounts.size(), 1);
        QCOMPARE(accounts.first().period, 60);
        QCOMPARE(accounts.first().code, QString());
    }

    /// The daemon answers every D-Bus call on one thread, so listing must not wait for the key
    void testListsCredentialsWhileCardIsInUse()
    {
        putExistingCredentialOnKey();
        readAccounts();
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

    QStringList listedNames()
    {
        QStringList names;
        for (const OathCredential &listed : m_device->fetchCredentialsSync()) {
            names.append(listed.originalName);
        }
        return names;
    }

    static void putExistingCredentialOnKey()
    {
        key->addAccount({.name = NAME.toUtf8()});
    }

    /// Codes can only be generated for accounts that the device knows
    void readAccounts()
    {
        m_device->updateCredentialCacheAsync();
        QTRY_COMPARE(m_device->credentials().size(), 1);
        QThreadPool::globalInstance()->waitForDone();
    }

    /// @return The code for the account NAME, or why there is none
    QString code()
    {
        const Result<GenerateCodeResult> result = m_device->generateCode(NAME);
        return result.isSuccess() ? result.value().code : result.error();
    }

    std::unique_ptr<OathDevice> m_device;
};

QTEST_MAIN(TestOathDevice)
#include "test_oath_device.moc"
