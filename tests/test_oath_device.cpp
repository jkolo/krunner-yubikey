/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDeadlineTimer>
#include <QFuture>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <QThreadPool>
#include <QtConcurrent>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>

#include <winscard.h>

#include "daemon/oath/oath_device.h"
#include "helpers/log_capture.h"
#include "helpers/outcome.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"
#include "mocks/virtual_yubikey.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString DEVICE_ID = QStringLiteral("1234567890ABCDEF");
const QString OTHER_DEVICE_ID = QStringLiteral("FEDCBA0987654321");
const QString NAME = QStringLiteral("GitHub:user");

/// @return What has come out of it
using Request = std::function<QString(OathDevice &)>;

/// Nitrokeys also list saved passwords and other entries that give no codes
constexpr std::initializer_list<OathType> OTHER_ENTRIES = {OathType{0x3}, OathType{0x4}, OathType{0xF}};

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
        QTest::newRow("Nitrokey with firmware 1.5") << true << Version(4, 11, 0) << QString();
        QTest::newRow("Nitrokey with firmware 1.4") << true << Version(4, 10, 0) << QString();
    }

    void init()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        QFETCH_GLOBAL(const Version, version);
        QFETCH_GLOBAL(const QString, password);
        VirtualPcsc::reset();
        if (nitrokey) {
            connectKey(std::make_shared<VirtualNitrokey>(DEVICE_ID, version));
        } else {
            const auto yubiKey = std::make_shared<VirtualYubiKey>(DEVICE_ID, version);
            yubiKey->setPassword(password);
            connectKey(yubiKey);
        }
        m_device->suggestPassword(password);
    }

    void cleanup()
    {
        VirtualPcsc::setCardsInUse(false);
        QThreadPool::globalInstance()->waitForDone();  // adding a credential makes the device re-read them
        m_device.reset();
        QStringList misuse = VirtualPcsc::misuse();
        misuse.removeIf([](const QString &problem) { return problem.endsWith(QStringLiteral("in the GUI thread")); });
        QCOMPARE(misuse, QStringList());
        QCOMPARE(VirtualPcsc::openHandles(), 0);
        QCOMPARE(VirtualPcsc::openContexts(), 0);
    }

    void testAddsNewCredential()
    {
        QCOMPARE(outcome(m_device->addCredential(credential(), OathDevice::IfExists::Refuse)), "success");

        QVERIFY(m_key->account(NAME.toUtf8()));
    }

    void testAddsLongSecrets_data()
    {
        QTest::addColumn<int>("length");
        QTest::addColumn<OathAlgorithm>("algorithm");
        QTest::addColumn<QString>("firstCode");  // from Python's hmac
        QTest::newRow("70 bytes for SHA-1") << 70 << OathAlgorithm::SHA1 << QStringLiteral("503284");
        QTest::newRow("70 bytes for SHA-256") << 70 << OathAlgorithm::SHA256 << QStringLiteral("446254");
        QTest::newRow("120 bytes for SHA-512") << 120 << OathAlgorithm::SHA512 << QStringLiteral("851264");
        QTest::newRow("128 bytes for SHA-512") << 128 << OathAlgorithm::SHA512 << QStringLiteral("743649");
        QTest::newRow("130 bytes for SHA-512") << 130 << OathAlgorithm::SHA512 << QStringLiteral("920145");
    }

    /// A key takes at most as many bytes as a block of the hash function has
    void testAddsLongSecrets()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        QFETCH(const int, length);
        QFETCH(const OathAlgorithm, algorithm);
        QFETCH(const QString, firstCode);
        if (nitrokey && algorithm == OathAlgorithm::SHA512) {
            QSKIP("Nitrokeys do not know SHA-512");
        }
        OathCredentialData data = credential();
        data.type = OathType::HOTP;
        data.algorithm = algorithm;
        // "1234567890" in Base32 takes 16 characters, so five bytes always take eight
        data.secret = QStringLiteral("GEZDGNBVGY3TQOJQ").repeated(13).left((length * 8 + 4) / 5);

        QCOMPARE(outcome(m_device->addCredential(data)), "success");

        readAccounts();
        QCOMPARE(code(), firstCode);
    }

    /// A part of a letter in the name would make the account unusable, also in other programs
    void testShortensNameAfterWholeLetter()
    {
        const QString shortened(63, QLatin1Char('x'));
        OathCredentialData data = credential(shortened + QStringLiteral("żz"));
        data.type = OathType::HOTP;

        QCOMPARE(outcome(m_device->addCredential(data)), "success");

        readAccounts();
        QCOMPARE(m_device->credentials().first().originalName, shortened);
        QCOMPARE(code(shortened), QStringLiteral("282760"));
    }

    void testRefusesToOverwrite_data()
    {
        QTest::addColumn<QByteArray>("nameOnKey");
        QTest::addColumn<QString>("newName");
        QTest::newRow("same name") << NAME.toUtf8() << NAME;
        // Devices store 64 bytes of a name, and "ż" takes two of them
        const QByteArray longName = QByteArrayLiteral("x").repeated(63);
        QTest::newRow("long name cut off") << longName + 'y' << QString::fromUtf8(longName + "yz");
        QTest::newRow("long name cut off before a letter") << longName << QString::fromUtf8(longName + "ż");
    }

    /// The device has not read the key yet here, so it must not rely on what it remembers
    void testRefusesToOverwrite()
    {
        QFETCH(const QByteArray, nameOnKey);
        QFETCH(const QString, newName);
        m_key->addAccount({.name = nameOnKey});

        QCOMPARE(outcome(m_device->addCredential(credential(newName), OathDevice::IfExists::Refuse)), "AlreadyExists");

        QCOMPARE(writes(), 0);
    }

    void testRefusesToOverwriteOtherEntries()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        if (!nitrokey) {
            QSKIP("YubiKeys have no other entries");
        }
        for (const OathType kind : OTHER_ENTRIES) {
            m_key->addAccount({.name = NAME.toUtf8(), .type = kind});

            QCOMPARE(outcome(m_device->addCredential(credential(), OathDevice::IfExists::Refuse)), "AlreadyExists");

            QCOMPARE(writes(), 0);
        }
    }

    void testOverwritesUnlessToldOtherwise()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        QFETCH_GLOBAL(const Version, version);
        const bool refuses = nitrokey && version >= Version(4, 13, 0);
        putExistingCredentialOnKey();

        QCOMPARE(outcome(m_device->addCredential(credential())), refuses ? "AlreadyExists" : "success");

        QCOMPARE(writes(), 1);
    }

    void testWritesNothingIfExistingNamesAreUnknown()
    {
        putExistingCredentialOnKey();
        VirtualPcsc::setAnswerHook([](const QByteArray &command, QByteArray &answer) {
            if (isList(command)) {
                answer = QByteArray::fromHex("6f00");
            }
        });

        QCOMPARE(outcome(m_device->addCredential(credential(), OathDevice::IfExists::Refuse)), "Protocol (0x6f00)");

        QCOMPARE(writes(), 0);
    }

    void testMissingPasswordIsExplained()
    {
        QFETCH_GLOBAL(const QString, password);
        if (password.isEmpty()) {
            QSKIP("only for keys with a password");
        }
        openDevice();  // which has not been told the password

        QCOMPARE(outcome(m_device->addCredential(credential(), OathDevice::IfExists::Refuse)), "PasswordRequired");
    }

    void testConcurrentAddsWriteOnce()
    {
        // Give both calls the time to see that the name is free. Only one of them should get that far.
        VirtualPcsc::setAnswerHook([asked = std::make_shared<QSemaphore>()](const QByteArray &command, QByteArray &) {
            if (isList(command)) {
                asked->release();
                asked->tryAcquire(2, 200);
            }
        });
        const auto add = [this] { return m_device->addCredential(credential(), OathDevice::IfExists::Refuse); };
        const QFuture<OathResult<void>> first = QtConcurrent::run(add);
        const QFuture<OathResult<void>> second = QtConcurrent::run(add);

        QVERIFY(first.result().has_value() != second.result().has_value());
        QCOMPARE(writes(), 1);
    }

    void testCanBeCancelledWhileWaitingForCard()
    {
        VirtualPcsc::setCardsInUse(true);
        std::stop_source source;
        const QFuture<OathResult<void>> future = QtConcurrent::run([this, cancelled = source.get_token()] {
            return m_device->addCredential(credential(), OathDevice::IfExists::Refuse, cancelled);
        });
        QTRY_VERIFY(VirtualPcsc::isCardAwaited());
        source.request_stop();

        VirtualPcsc::setCardsInUse(false);

        QCOMPARE(outcome(future.result()), "Cancelled");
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
        connectKey(std::make_shared<ImpostorKey>(proof));

        QCOMPARE(outcome(m_device->authenticateWithPassword(password)), "WrongPassword");

        QCOMPARE(outcome(m_device->fetchCredentials()), "PasswordRequired");  // so it is not used from now on
    }

    void testChangesPassword_data()
    {
        QTest::addColumn<QString>("newPassword");
        QTest::newRow("another one") << QStringLiteral("new");
        QTest::newRow("none") << QString();
    }

    void testChangesPassword()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        if (nitrokey) {
            QSKIP("Nitrokeys know no passwords");
        }
        QFETCH_GLOBAL(const QString, password);
        QFETCH(const QString, newPassword);

        QCOMPARE(outcome(m_device->changePassword(password, newPassword)), "success");

        QVERIFY(std::static_pointer_cast<VirtualYubiKey>(m_key)->hasPassword(newPassword));
        QCOMPARE(outcome(m_device->fetchCredentials()), "success");
    }

    void testChangesPasswordOnlyWithOldOne()
    {
        QFETCH_GLOBAL(const QString, password);
        if (password.isEmpty()) {
            QSKIP("only for keys with a password");
        }

        QCOMPARE(outcome(m_device->changePassword(QStringLiteral("wrong"), QStringLiteral("new"))), "WrongPassword");

        QVERIFY(std::static_pointer_cast<VirtualYubiKey>(m_key)->hasPassword(password));
    }

    /// D-Bus requests set the password in one thread while others use it
    void testPasswordCanBeSetDuringOtherRequests()
    {
        QFETCH_GLOBAL(const QString, password);
        if (password.isEmpty()) {
            QSKIP("only for keys with a password");
        }
        std::atomic<bool> done = false;
        const QFuture<void> setting = QtConcurrent::run([&] {
            while (!done) {
                m_device->suggestPassword(password);
                std::ignore = m_device->authenticateWithPassword(password);
            }
        });
        int failed = 0;
        for (const QDeadlineTimer deadline(500); !deadline.hasExpired();) {
            failed += m_device->fetchCredentials() ? 0 : 1;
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
            m_key->addAccount({.name = names.last().toUtf8()});
        }

        QCOMPARE(listedNames(), names);
    }

    /// Other programs let the user choose names of up to 128 bytes
    void testWorksWithLongNames()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        if (!nitrokey) {
            QSKIP("YubiKeys store 64 bytes of a name");
        }
        const QString longName(128, QLatin1Char('x'));
        m_key->addAccount({.name = longName.toUtf8(), .type = OathType::HOTP});
        m_key->addAccount({.name = NAME.toUtf8()});

        m_device->updateCredentialCacheAsync();
        QTRY_COMPARE(m_device->credentials().size(), 2);

        QCOMPARE(m_device->credentials().first().originalName, longName);
        QCOMPARE(m_device->credentials().last().originalName, NAME);
        QCOMPARE(code(longName), QStringLiteral("755224"));
    }

    /// Whatever sends such answers must not keep a thread busy forever
    void testGivesUpOnEndlessAnswer()
    {
        int parts = 0;
        VirtualPcsc::setAnswerHook([&parts](const QByteArray &command, QByteArray &answer) {
            const quint8 instruction = command.at(1);
            if (isList(command) || instruction == 0xA5 || instruction == 0xC0) {
                answer = QByteArray::fromHex(++parts < 2000 ? "6100" : "6f00");
            }
        });

        QCOMPARE(outcome(m_device->fetchCredentials()), "Protocol");

        QCOMPARE_LT(parts, 2000);
    }

    void testListsOnlyAccountsWithCodes()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        if (!nitrokey) {
            QSKIP("YubiKeys have no other entries");
        }
        m_key->addAccount({.name = "TOTP"});
        m_key->addAccount({.name = "HOTP", .type = OathType::HOTP});
        for (const OathType kind : OTHER_ENTRIES) {
            m_key->addAccount({.name = "kind " + QByteArray::number(qToUnderlying(kind)), .type = kind});
        }

        QCOMPARE(listedNames(), QStringList({QStringLiteral("TOTP"), QStringLiteral("HOTP")}));
    }

    void testKnowsWhichAccountsNeedTouch()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        QFETCH_GLOBAL(const Version, version);
        const bool tellsTouch = !nitrokey || version >= Version(4, 11, 0);
        m_key->addAccount({.name = "touch", .touch = true});
        m_key->addAccount({.name = "no touch"});

        const QList<OathCredential> accounts = m_device->fetchCredentials().value_or({});

        QCOMPARE(accounts.size(), 2);
        QCOMPARE(accounts.first().requiresTouch, tellsTouch);
        QVERIFY(!accounts.last().requiresTouch);
    }

    /// The first codes of the example in RFC 4226, appendix D. The key counts them itself.
    void testCalculatesHotpCodes()
    {
        m_key->addAccount({.name = NAME.toUtf8(), .type = OathType::HOTP});
        readAccounts();

        QCOMPARE(code(), QStringLiteral("755224"));
        QCOMPARE(code(), QStringLiteral("287082"));
    }

    void testTellsThatKeyIsFull_data()
    {
        QTest::addColumn<Version>("version");
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<QString>("error");
        QTest::newRow("NEO") << Version(0, 2, 1) << QByteArray::fromHex("6f00") << "KeyFull";
        QTest::newRow("YubiKey 5") << Version(5, 4, 3) << QByteArray::fromHex("6a84") << "KeyFull";
        QTest::newRow("another problem") << Version(5, 4, 3) << QByteArray::fromHex("6f00") << "Protocol (0x6f00)";
    }

    /// Some NEOs do not know the status word that says so
    void testTellsThatKeyIsFull()
    {
        QFETCH(const Version, version);
        QFETCH(const QByteArray, answer);
        connectKey(std::make_shared<VirtualYubiKey>(DEVICE_ID, version));
        VirtualPcsc::setAnswerHook([answer](const QByteArray &command, QByteArray &answerOfKey) {
            if (command.at(1) == 0x01) {
                answerOfKey = answer;
            }
        });

        QTEST(outcome(m_device->addCredential(credential())), "error");
    }

    /// The length of the data is a single byte in a command
    void testSendsNoBrokenCommands()
    {
        QCOMPARE(outcome(m_device->deleteCredential(QString(250, u'x'))), "NoSuchCredential");
        QCOMPARE(outcome(m_device->deleteCredential(QString(500, u'x'))), "InvalidData");
    }

    /// People send logs around when something does not work
    void testLogsNoSecrets()
    {
        QFETCH_GLOBAL(const QString, password);
        m_key->addAccount({.name = NAME.toUtf8(), .type = OathType::HOTP});
        const LogCapture log;

        readAccounts();
        QCOMPARE(code(), QStringLiteral("755224"));
        const OathCredentialData added = credential(QStringLiteral("new"));
        QVERIFY(m_device->addCredential(added));

        QVERIFY(!log.messages().isEmpty());
        QCOMPARE(log.messagesWith(QStringLiteral("755224")), QStringList());
        QCOMPARE(log.messagesWith(added.secret), QStringList());
        if (!password.isEmpty()) {
            QCOMPARE(log.messagesWith(password), QStringList());
            QCOMPARE(log.messagesWith(QRegularExpression(QStringLiteral("\\b%1\\b").arg(password.size()))), QStringList());
        }
    }

    /// The log shows names, so the length of a whole command would tell the one of the secret in it
    void testLogTellsNothingAboutSecret()
    {
        const auto logOfAdding = [this](const QString &secret) {
            const LogCapture log;
            OathCredentialData data = credential();
            data.secret = secret;
            const bool added = m_device->addCredential(data).has_value();
            QThreadPool::globalInstance()->waitForDone();
            QStringList messages = log.messages();
            messages.sort();  // several threads write them
            std::ignore = m_device->deleteCredential(NAME);
            QThreadPool::globalInstance()->waitForDone();
            return added ? messages : QStringList();
        };

        logOfAdding(QString(32, u'A'));  // Only the first time, the device was not ready before
        const QStringList log = logOfAdding(QString(32, u'A'));

        QVERIFY(!log.isEmpty());
        QCOMPARE(logOfAdding(QString(64, u'A')), log);
    }

    void testWorksAfterReset_data()
    {
        QTest::addColumn<VirtualPcsc::Reset>("reset");
        QTest::newRow("reset") << VirtualPcsc::Reset::Warm;
        QTest::newRow("power cut") << VirtualPcsc::Reset::PowerCut;
        QTest::newRow("power lost") << VirtualPcsc::Reset::PowerLost;
        QTest::newRow("reset while connecting") << VirtualPcsc::Reset::WarmWhileConnecting;
        QTest::newRow("power cut while connecting") << VirtualPcsc::Reset::PowerCutWhileConnecting;
    }

    /// After a reset by another application, the key has also forgotten the password
    void testWorksAfterReset()
    {
        QFETCH(const VirtualPcsc::Reset, reset);
        m_key->addAccount({.name = NAME.toUtf8(), .type = OathType::HOTP});
        readAccounts();

        VirtualPcsc::resetCard(reader(), reset);

        QCOMPARE(code(), QStringLiteral("755224"));
        QCOMPARE(VirtualPcsc::openHandles(), 1);  // PC/SC has only a few of them for each context
    }

    void testConnectsAfterReset_data() { testWorksAfterReset_data(); }

    void testConnectsAfterReset()
    {
        QFETCH_GLOBAL(const QString, password);
        QFETCH(const VirtualPcsc::Reset, reset);
        putExistingCredentialOnKey();
        m_device.reset();
        VirtualPcsc::resetCard(reader(), reset);

        openDevice();
        QVERIFY(m_device);
        m_device->suggestPassword(password);

        QCOMPARE(listedNames(), QStringList(NAME));
        QCOMPARE(VirtualPcsc::openHandles(), 1);
    }

    void testNeverUsesOtherKey_data()
    {
        QTest::addColumn<Request>("request");
        const auto addRequest = [](const char *name, const Request &request) { QTest::newRow(name) << request; };
        addRequest("list", [](OathDevice &device) { return outcome(device.fetchCredentials()); });
        addRequest("calculate", [](OathDevice &device) { return outcome(device.generateCode(NAME)); });
        addRequest("add", [](OathDevice &device) { return outcome(device.addCredential(credential())); });
        addRequest("delete", [](OathDevice &device) { return outcome(device.deleteCredential(NAME)); });
        addRequest("set password", [](OathDevice &device) {
            QFETCH_GLOBAL(const QString, password);
            return outcome(device.changePassword(password, QStringLiteral("new")));
        });
    }

    /// If another program resets the new card, PC/SC does not tell any more that the old one is gone
    void testNeverUsesOtherKey()
    {
        QFETCH(const Request, request);
        putExistingCredentialOnKey();
        readAccounts();
        const auto otherKey = std::make_shared<VirtualYubiKey>(OTHER_DEVICE_ID);
        otherKey->addAccount({.name = NAME.toUtf8(), .type = OathType::HOTP});

        VirtualPcsc::placeCard(reader(), otherKey);
        VirtualPcsc::resetCard(reader(), VirtualPcsc::Reset::Warm);

        QCOMPARE(request(*m_device), "CardGone");
        QCOMPARE(request(*m_device), "CardGone");
        const std::optional<VirtualAccount> account = otherKey->account(NAME.toUtf8());
        QVERIFY(account);
        QCOMPARE(account->type, OathType::HOTP);
        QCOMPARE(account->counter, 0U);
        QVERIFY(otherKey->hasPassword(QString()));
    }

    void testOtherKeyTellsNothingAboutPassword()
    {
        const auto otherKey = std::make_shared<VirtualYubiKey>(OTHER_DEVICE_ID);
        otherKey->setPassword(QStringLiteral("other"));
        VirtualPcsc::placeCard(reader(), otherKey);
        VirtualPcsc::resetCard(reader(), VirtualPcsc::Reset::Warm);

        QCOMPARE(outcome(m_device->fetchCredentials()), "CardGone");

        QCOMPARE(m_device->hasValidPassword(), true);
        QCOMPARE(otherKey->commands(0xA3).size(), 0);
    }

    void testTellsThatKeyIsGone()
    {
        VirtualPcsc::unplug(reader());

        QCOMPARE(outcome(m_device->fetchCredentials()), "CardGone");
        QCOMPARE(outcome(m_device->fetchCredentials()), "CardGone");
    }

    void testTellsThatServiceStopsMeanwhile()
    {
        VirtualPcsc::setCardsInUse(true);
        const QFuture<QString> request = QtConcurrent::run([this] { return outcome(m_device->fetchCredentials()); });
        QTRY_VERIFY(VirtualPcsc::isCardAwaited());

        VirtualPcsc::setServiceRunning(false);

        QCOMPARE(request.result(), "CardGone");
        QCOMPARE(outcome(m_device->fetchCredentials()), "CardGone");
    }

    /// A request can come before the first reading of the accounts, or after that has failed
    void testTellsWhyAccountsAreUnknown()
    {
        putExistingCredentialOnKey();
        QCOMPARE(code(), "NotReady");

        VirtualPcsc::setErrorHook([](const QByteArray &command) {
            const bool isListed = command.startsWith(QByteArray::fromHex("00a40001")) || command.startsWith(QByteArray::fromHex("00a1"));
            return isListed ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS;
        });
        m_device->updateCredentialCacheAsync();
        QTRY_COMPARE(m_device->state(), DeviceState::Error);
        QCOMPARE(code(), "Pcsc (0x80100016)");

        VirtualPcsc::setErrorHook({});
        readAccounts();
        QCOMPARE(code().size(), 6);
        QCOMPARE(code(QStringLiteral("GitHub:other")), "NoSuchCredential");
    }

    void testTriesAgainIfKeyDoesNotStart()
    {
        m_key->addAccount({.name = NAME.toUtf8(), .type = OathType::HOTP});
        readAccounts();
        VirtualPcsc::resetCard(reader(), VirtualPcsc::Reset::PowerCut);
        VirtualPcsc::setCardsStarting(false);
        QVERIFY(!m_device->generateCode(NAME));

        VirtualPcsc::setCardsStarting(true);

        QCOMPARE(code(), QStringLiteral("755224"));
    }

    /// Keys that calculate codes while they list their accounts do it for periods of 30 seconds
    void testListsNoCodesForOtherPeriods()
    {
        m_key->addAccount({.name = "60/" + NAME.toUtf8()});

        const QList<OathCredential> accounts = m_device->fetchCredentials().value_or({});

        QCOMPARE(accounts.size(), 1);
        QCOMPARE(accounts.first().period, 60);
        QCOMPARE(accounts.first().code, QString());
    }

    /// The daemon answers every D-Bus call on one thread, so listing must not wait for the key
    void testListsCredentialsWhileCardIsInUse()
    {
        putExistingCredentialOnKey();
        readAccounts();
        VirtualPcsc::setCardsInUse(true);
        m_device->updateCredentialCacheAsync();
        QTRY_VERIFY(VirtualPcsc::isCardAwaited());

        const QFuture<qsizetype> listed = QtConcurrent::run([this] { return m_device->credentials().size(); });

        const bool answeredInTime = QTest::qWaitFor([&listed] { return listed.isFinished(); }, 1000);
        VirtualPcsc::setCardsInUse(false);
        QVERIFY(answeredInTime);
        QCOMPARE(listed.result(), 1);
    }

private:
    static bool isList(const QByteArray &command)
    {
        return command.startsWith(QByteArray::fromHex("00a100")) || command.startsWith(QByteArray::fromHex("00a400"));
    }

    static OathCredentialData credential(const QString &name = NAME)
    {
        OathCredentialData data;
        data.name = name;
        data.secret = QStringLiteral("JBSWY3DPEHPK3PXP");
        return data;
    }

    QStringList listedNames()
    {
        const OathResult<QList<OathCredential>> accounts = m_device->fetchCredentials();
        if (!accounts) {
            return {outcome(accounts)};
        }
        QStringList names;
        for (const OathCredential &account : *accounts) {
            names.append(account.originalName);
        }
        return names;
    }

    void putExistingCredentialOnKey()
    {
        m_key->addAccount({.name = NAME.toUtf8()});
    }

    [[nodiscard]] qsizetype writes() const { return m_key->commands(0x01).size(); }

    void connectKey(const std::shared_ptr<VirtualOathDevice> &key)
    {
        m_device.reset();
        m_key = key;
        VirtualPcsc::plugIn(reader(), key);
        openDevice();
    }

    /// Only the name of the reader tells that an old Nitrokey is one
    static QString reader()
    {
        QFETCH_GLOBAL(const bool, nitrokey);
        return nitrokey ? QStringLiteral("Nitrokey Nitrokey 3 [CCID/ICCD Interface] 00 00") : QStringLiteral("Virtual reader");
    }

    void openDevice()
    {
        OathResult<std::unique_ptr<OathDevice>> opened = OathDevice::open(reader());
        QCOMPARE(outcome(opened), "success");
        m_device = *std::move(opened);
    }

    /// Codes can only be generated for accounts that the device knows
    void readAccounts()
    {
        m_device->updateCredentialCacheAsync();
        QTRY_COMPARE(m_device->credentials().size(), 1);
        QThreadPool::globalInstance()->waitForDone();
    }

    /// @return The code for an account, or why there is none
    QString code(const QString &name = NAME)
    {
        const OathResult<GenerateCodeResult> code = m_device->generateCode(name);
        return code ? code->code : outcome(code);
    }

    std::shared_ptr<VirtualOathDevice> m_key;
    std::unique_ptr<OathDevice> m_device;
};

QTEST_MAIN(TestOathDevice)
#include "test_oath_device.moc"
