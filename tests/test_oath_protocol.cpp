/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QtTest>
#include <functional>
#include "daemon/oath/oath_protocol.h"
#include "helpers/log_capture.h"

using namespace YubiKeyOath::Shared;
using namespace YubiKeyOath::Daemon;

namespace {

/// The secret of the examples in RFC 4226 and RFC 6238
const QByteArray SECRET = "12345678901234567890";

/// @return The bytes 0, 1, 2, …
QByteArray countedBytes(int size)
{
    QByteArray bytes;
    for (int i = 0; i < size; ++i) {
        bytes += static_cast<char>(i);
    }
    return bytes;
}

QString base32(const QByteArray &bytes)
{
    static const QString alphabet = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567");
    QString text;
    quint32 buffer = 0;
    int bits = 0;
    for (const char byte : bytes) {
        buffer = buffer << 8 | static_cast<quint8>(byte);
        for (bits += 8; bits >= 5; bits -= 5) {
            text += alphabet.at(buffer >> (bits - 5) & 31);
        }
    }
    return bits > 0 ? text + alphabet.at(buffer << (5 - bits) & 31) : text;
}

} // namespace

/**
 * @brief Tests of what is sent to a key and of how its answers are read
 */
class TestOathProtocol : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testFormatCode_data();
    void testFormatCode();
    void testBase32();
    void testCurrentTimeStep();

    void testCommands_data();
    void testCommands();

    void testSelectResponse_data();
    void testSelectResponse();
    void testListResponse();
    void testListResponseWithProperties();
    void testNames_data();
    void testNames();
    void testCalculateResponse();
    void testCalculateAllResponse();
    void testRefusesWrongFields_data();
    void testRefusesWrongFields();
    void testAnswersCutOff();
    void testErrors_data();
    void testErrors();
};

void TestOathProtocol::testFormatCode_data()
{
    QTest::addColumn<QByteArray>("value");
    QTest::addColumn<QString>("code");
    // The first value of the example in RFC 4226, appendix D
    QTest::newRow("as in the RFC") << QByteArray::fromHex("064c93cf18") << QStringLiteral("755224");
    QTest::newRow("with the bit that does not count") << QByteArray::fromHex("06cc93cf18") << QStringLiteral("755224");
    QTest::newRow("8 digits") << QByteArray::fromHex("0800989680") << QStringLiteral("10000000");
    QTest::newRow("starts with zeros") << QByteArray::fromHex("060000007b") << QStringLiteral("000123");
    // The key decides about the number of digits
    QTest::newRow("more digits than the value has") << QByteArray::fromHex("204c93cf18")
                                                  << QStringLiteral("00000000000000000000001284755224");
    QTest::newRow("no digits") << QByteArray::fromHex("004c93cf18") << QString();
    QTest::newRow("too short") << QByteArray::fromHex("064c93cf") << QString();
    QTest::newRow("empty") << QByteArray() << QString();
}

void TestOathProtocol::testFormatCode()
{
    QFETCH(const QByteArray, value);
    QFETCH(const QString, code);

    QCOMPARE(OathProtocol::formatCode(value), code);
}

void TestOathProtocol::testBase32()
{
    const LogCapture log;

    QCOMPARE(OathProtocol::decodeBase32(QStringLiteral("jbswy3dpehpk3pxp")), QByteArray("Hello!\xde\xad\xbe\xef"));
    QCOMPARE(OathProtocol::decodeBase32(QStringLiteral("JBSW!3DP")), QByteArray());

    QCOMPARE(log.messagesWith(QStringLiteral("!")), QStringList());
}

void TestOathProtocol::testCurrentTimeStep()
{
    const qint64 before = QDateTime::currentSecsSinceEpoch();
    const OathProtocol::TimeStep step = OathProtocol::currentTimeStep(60);
    const qint64 after = QDateTime::currentSecsSinceEpoch();

    QVERIFY(step.validUntil > before);
    QVERIFY(step.validUntil <= after + 60);
    QCOMPARE(step.validUntil % 60, 0);
    // The challenge is the number of the time step in 8 bytes, most significant byte first
    QCOMPARE(step.challenge.toHex(), QByteArray::number(step.validUntil / 60 - 1, 16).rightJustified(16, '0'));
}

/// What yubikit 5.9.2 sends, recorded with a fake connection. The rows say where a command has to differ.
void TestOathProtocol::testCommands_data()
{
    QTest::addColumn<QByteArray>("command");
    QTest::addColumn<QByteArray>("expected");
    const auto addRow = [](const char *title, const CommandApdu &command, const QByteArray &expected) {
        QTest::newRow(title) << command.toBytes().toHex() << expected;
    };

    // A Nitrokey only answers at once if the command says how long the answer may be (last byte)
    addRow("select", OathProtocol::createSelectCommand(), "00a4040007a000000527210100");

    const QString name = QStringLiteral("GitHub:user");
    const QString minuteName = QStringLiteral("60/GitHub:user");
    const QByteArray first = QByteArray::fromHex("0000000000000001");
    const QByteArray minute = QByteArray::fromHex("00000000011a91f6");
    addRow("calculate TOTP", OathProtocol::createCalculateCommand(name, first),
           "00a2000117710b4769744875623a7573657274080000000000000001");
    addRow("calculate TOTP of 60 s", OathProtocol::createCalculateCommand(minuteName, minute),
           "00a200011a710e36302f4769744875623a75736572740800000000011a91f6");
    addRow("calculate HOTP", OathProtocol::createCalculateCommand(name, {}), "00a200010f710b4769744875623a757365727400");
    addRow("calculate all", OathProtocol::createCalculateAllCommand(first), "00a400010a74080000000000000001");
    addRow("list", OathProtocol::createListCommand(), "00a1000000");
    addRow("list with properties", OathProtocol::createListCommand(true), "00a10000010100");  // trussed-secrets-app

    const auto addPut = [&addRow](const char *title, const QByteArray &secret, const QByteArray &expected,
                                  const std::function<void(OathCredentialData &)> &change = {}) {
        OathCredentialData data;
        data.name = QStringLiteral("a");
        data.secret = base32(secret);
        if (change) {
            change(data);
        }
        const std::optional<CommandApdu> command = OathProtocol::createPutCommand(data);
        QVERIFY(command);
        addRow(title, *command, expected);
    };
    addPut("put TOTP", SECRET, "0001000025710b4769744875623a75736572731621063132333435363738393031323334353637383930",
           [&name](OathCredentialData &data) { data.name = name; });
    addPut("put TOTP of 60 s", SECRET,
           "0001000028710e36302f4769744875623a75736572731621063132333435363738393031323334353637383930",
           [&minuteName](OathCredentialData &data) { data.name = minuteName; });
    addPut("put short secret", QByteArray::fromHex("48656c6c6f21deadbeef"),
           "00010000157101617310210648656c6c6f21deadbeef00000000");
    addPut("put with touch", SECRET, "000100001d7101617316220831323334353637383930313233343536373839307802",
           [](OathCredentialData &data) {
               data.algorithm = OathAlgorithm::SHA256;
               data.digits = 8;
               data.requireTouch = true;
           });
    // yubikit leaves a counter of 0 out
    addPut("put HOTP", SECRET, "00010000217101617316110631323334353637383930313233343536373839307a0400000000",
           [](OathCredentialData &data) { data.type = OathType::HOTP; });
    addPut("put HOTP with counter", SECRET, "00010000217101617316110631323334353637383930313233343536373839307a0401020304",
           [](OathCredentialData &data) {
               data.type = OathType::HOTP;
               data.counter = 0x01020304;
           });
    addPut("put HOTP with touch", SECRET,
           "000100002371016173161106313233343536373839303132333435363738393078027a0400000001",
           [](OathCredentialData &data) {
               data.type = OathType::HOTP;
               data.counter = 1;
               data.requireTouch = true;
           });
    // A key takes no secrets that are longer than a block of the hash function
    const auto sha256 = [](OathCredentialData &data) { data.algorithm = OathAlgorithm::SHA256; };
    const auto sha512 = [](OathCredentialData &data) { data.algorithm = OathAlgorithm::SHA512; };
    addPut("put 64 bytes for SHA-1", countedBytes(64), "000100004771016173422106" + countedBytes(64).toHex());
    addPut("put 65 bytes for SHA-1", countedBytes(65), "000100001b7101617316210669bd728ad6e13cd76ff19751fde427b00e395746");
    addPut("put 65 bytes for SHA-256", countedBytes(65),
           "0001000027710161732222064bfd2c8b6f1eec7a2afeb48b934ee4b2694182027e6d0fc075074f2fabb31781", sha256);
    addPut("put 100 bytes for SHA-512", countedBytes(100), "000100006b71016173662306" + countedBytes(100).toHex(), sha512);
    addPut("put 128 bytes for SHA-512", countedBytes(128), "00010000887101617381822306" + countedBytes(128).toHex(), sha512);
    addPut("put 129 bytes for SHA-512", countedBytes(129),
           "0001000047710161734223061d9da57fbbdab09afb3506ab2d223d06109d65c1c8ad197f50138f714bc4c3f2"
           "fe5787922639c680acad1c651f955990425954ce2cba0c5cc83f2667d878eb0f", sha512);
    addRow("delete", OathProtocol::createDeleteCommand(name), "000200000d710b4769744875623a75736572");

    const QByteArray challenge = QByteArray::fromHex("a0a1a2a3a4a5a6a7");
    addRow("validate", OathProtocol::createValidateCommand(QByteArray::fromHex("bbc897374e60c2739a9001c4613cd364112a1a5e"), challenge),
           "00a30000207514bbc897374e60c2739a9001c4613cd364112a1a5e7408a0a1a2a3a4a5a6a7");
    addRow("set password", OathProtocol::createSetCodeCommand(QByteArray::fromHex("000102030405060708090a0b0c0d0e0f"), challenge,
                                                              QByteArray::fromHex("d9a165332c8ee235e0f0b39f82d91d8e2db7aece")),
           "0003000033731121000102030405060708090a0b0c0d0e0f7408a0a1a2a3a4a5a6a77514d9a165332c8ee235e0f0b39f82d91d8e2db7aece");
    addRow("remove password", OathProtocol::createRemoveCodeCommand(), "00030000027300");

    addRow("serial number from OTP", OathProtocol::createOtpGetSerialCommand(), "0001100000");
}

void TestOathProtocol::testCommands()
{
    QFETCH(const QByteArray, command);
    QFETCH(const QByteArray, expected);

    QCOMPARE(command, expected);
}

void TestOathProtocol::testSelectResponse_data()
{
    QTest::addColumn<QByteArray>("data");
    QTest::addColumn<QString>("deviceId");
    QTest::addColumn<QByteArray>("salt");
    QTest::addColumn<QByteArray>("challenge");
    QTest::addColumn<QString>("version");
    QTest::addColumn<quint32>("serialNumber");
    const quint32 serialNumber = 0x218a715f;
    QTest::newRow("YubiKey") << QByteArray("790305040371080102030405060708") << QStringLiteral("0102030405060708")
                             << QByteArray("0102030405060708") << QByteArray() << QStringLiteral("5.4.3") << 0U;
    QTest::newRow("YubiKey with password") << QByteArray("7903050403710801020304050607087408a0a1a2a3a4a5a6a77b0101")
                                           << QStringLiteral("0102030405060708") << QByteArray("0102030405060708")
                                           << QByteArray("a0a1a2a3a4a5a6a7") << QStringLiteral("5.4.3") << 0U;
    QTest::newRow("Nitrokey") << QByteArray("7903040d00710801020304050607088f04218a715f") << QStringLiteral("00000000218a715f")
                              << QByteArray("0102030405060708") << QByteArray() << QStringLiteral("4.13.0") << serialNumber;
    QTest::newRow("Nitrokey with PIN") << QByteArray("7903040d008201088f04218a715f") << QStringLiteral("00000000218a715f")
                                       << QByteArray() << QByteArray() << QStringLiteral("4.13.0") << serialNumber;
    // Nothing tells the keys apart
    QTest::newRow("without ID") << QByteArray("7903050403") << QString() << QByteArray() << QByteArray() << QString() << 0U;
}

void TestOathProtocol::testSelectResponse()
{
    QFETCH(const QByteArray, data);
    QFETCH(const QString, deviceId);
    QFETCH(const QByteArray, salt);
    QFETCH(const QByteArray, challenge);
    QFETCH(const QString, version);
    QFETCH(const quint32, serialNumber);

    const std::optional<OathProtocol::SelectResponse> response = OathProtocol::parseSelectResponse(QByteArray::fromHex(data));

    QCOMPARE(response.has_value(), !deviceId.isEmpty());
    if (response) {
        QCOMPARE(response->deviceId, deviceId);
        QCOMPARE(response->salt.toHex(), salt);
        QCOMPARE(response->challenge.toHex(), challenge);
        QCOMPARE(response->version.toString(), version);
        QCOMPARE(response->serialNumber, serialNumber);
    }
}

void TestOathProtocol::testListResponse()
{
    // Tag 72, length, type (upper four bits) and algorithm (lower four bits), name
    const QByteArray data = QByteArray::fromHex("7211" "21") + "Google:user@test"  // TOTP, SHA-1
        + QByteArray::fromHex("7207" "12") + "GitHub"                              // HOTP, SHA-256
        + QByteArray::fromHex("7209" "41") + "HMAC key";                           // gives no codes

    const std::optional<QList<OathCredential>> credentials = OathProtocol::parseListResponse(data);

    QVERIFY(credentials);
    QCOMPARE(credentials->size(), 2);
    const OathCredential &totp = credentials->at(0);
    QCOMPARE(totp.originalName, QStringLiteral("Google:user@test"));
    QCOMPARE(totp.type, OathType::TOTP);
    QCOMPARE(totp.algorithm, OathAlgorithm::SHA1);
    QVERIFY(totp.isTotp);
    const OathCredential &hotp = credentials->at(1);
    QCOMPARE(hotp.originalName, QStringLiteral("GitHub"));
    QCOMPARE(hotp.type, OathType::HOTP);
    QCOMPARE(hotp.algorithm, OathAlgorithm::SHA256);
    QVERIFY(!hotp.isTotp);

    // Here, the entry without codes counts, too: its name is not free
    QCOMPARE(OathProtocol::parseListedNames(data),
             QStringList({QStringLiteral("Google:user@test"), QStringLiteral("GitHub"), QStringLiteral("HMAC key")}));
    // A key without entries
    QCOMPARE(OathProtocol::parseListedNames({}), QStringList());
}

/// The last byte of an entry are its properties, of which 01 stands for touch
void TestOathProtocol::testListResponseWithProperties()
{
    const auto credentials = OathProtocol::parseListResponse(QByteArray::fromHex("7205" "21" "616263" "01"
                                                                                 "7205" "21" "646566" "00"), true);

    QVERIFY(credentials);
    QCOMPARE(credentials->size(), 2);
    QCOMPARE(credentials->at(0).originalName, QStringLiteral("abc"));
    QVERIFY(credentials->at(0).requiresTouch);
    QCOMPARE(credentials->at(1).originalName, QStringLiteral("def"));
    QVERIFY(!credentials->at(1).requiresTouch);
}

/// How yubikit splits names (_parse_cred_id)
void TestOathProtocol::testNames_data()
{
    QTest::addColumn<QByteArray>("typeAndAlgorithm");
    QTest::addColumn<QByteArray>("name");
    QTest::addColumn<int>("period");
    QTest::addColumn<QString>("issuer");
    QTest::addColumn<QString>("account");
    const QByteArray totp = "21";
    const QByteArray hotp = "11";
    const auto addRow = [](const QByteArray &type, const QByteArray &name, int period, const char *issuer, const char *account) {
        QTest::addRow("%s %s", type == "21" ? "TOTP" : "HOTP", name.constData())
            << type << name << period << QString::fromUtf8(issuer) << QString::fromUtf8(account);
    };
    addRow(totp, "GitHub:user", 30, "GitHub", "user");
    addRow(totp, "60/GitHub:user", 60, "GitHub", "user");
    addRow(totp, "user", 30, "", "user");
    addRow(totp, "15/user", 15, "", "user");
    addRow(totp, "a:b:c", 30, "a", "b:c");
    addRow(totp, "a/b:c", 30, "a/b", "c");
    addRow(totp, ":user", 30, "", ":user");
    addRow(totp, "user:", 30, "", "user:");
    addRow(totp, "60/", 30, "", "60/");
    addRow(totp, "Zażółć:gęślą", 30, "Zażółć", "gęślą");
    // A key counts these codes itself, so there is no period
    addRow(hotp, "GitHub:user", 0, "GitHub", "user");
    addRow(hotp, "60/GitHub:user", 0, "60/GitHub", "user");
    addRow(hotp, "24/7", 0, "", "24/7");
}

void TestOathProtocol::testNames()
{
    QFETCH(const QByteArray, typeAndAlgorithm);
    QFETCH(const QByteArray, name);
    QFETCH(const int, period);
    QFETCH(const QString, issuer);
    QFETCH(const QString, account);
    const QByteArray entry = QByteArray::fromHex(typeAndAlgorithm) + name;

    const auto credentials = OathProtocol::parseListResponse(QByteArray::fromHex("72") + static_cast<char>(entry.size()) + entry);

    QVERIFY(credentials);
    QCOMPARE(credentials->size(), 1);
    const OathCredential &credential = credentials->first();
    QCOMPARE(credential.originalName, QString::fromUtf8(name));
    QCOMPARE(credential.period, period);
    QCOMPARE(credential.issuer, issuer);
    QCOMPARE(credential.account, account);
}

void TestOathProtocol::testCalculateResponse()
{
    QCOMPARE(OathProtocol::parseCalculateResponse(QByteArray::fromHex("7605" "064c93cf18")), QStringLiteral("755224"));
}

void TestOathProtocol::testCalculateAllResponse()
{
    constexpr qint64 validUntil = 1797961380;
    // Tag 71, length, name; then a tag for the kind of credential, length, number of digits
    const auto credentials = OathProtocol::parseCalculateAllResponse(QByteArray::fromHex("7104") + "TOTP"
                                                                         + QByteArray::fromHex("7605" "084c93cf18" "7104") + "HOTP"
                                                                         + QByteArray::fromHex("7701" "06" "7105") + "touch"
                                                                         + QByteArray::fromHex("7c01" "07" "7109") + "60/minute"
                                                                         + QByteArray::fromHex("7605" "064c93cf18"),
                                                                     validUntil);

    QVERIFY(credentials);
    QCOMPARE(credentials->size(), 4);
    const OathCredential &totp = credentials->at(0);
    QCOMPARE(totp.originalName, QStringLiteral("TOTP"));
    QVERIFY(totp.isTotp);
    QVERIFY(!totp.requiresTouch);
    QCOMPARE(totp.digits, 8);
    QCOMPARE(totp.code, QStringLiteral("84755224"));
    QCOMPARE(totp.validUntil, validUntil);
    const OathCredential &hotp = credentials->at(1);
    QVERIFY(!hotp.isTotp);
    QCOMPARE(hotp.digits, 6);
    QCOMPARE(hotp.code, QString());
    const OathCredential &touch = credentials->at(2);
    QVERIFY(touch.isTotp);
    QVERIFY(touch.requiresTouch);
    QCOMPARE(touch.digits, 7);
    QCOMPARE(touch.code, QString());
    // The key has calculated this one for a time step of 30 seconds
    const OathCredential &minute = credentials->at(3);
    QCOMPARE(minute.period, 60);
    QCOMPARE(minute.code, QString());
    QCOMPARE(minute.validUntil, 0);
}

void TestOathProtocol::testRefusesWrongFields_data()
{
    QTest::addColumn<QByteArray>("listed");
    QTest::addColumn<QByteArray>("calculated");
    QTest::newRow("other tag") << QByteArray("73022161") << QByteArray("7201617701" "06");
    QTest::newRow("empty") << QByteArray("7200") << QByteArray("7101617700");
    QTest::newRow("name without answer") << QByteArray("7101") << QByteArray("710161");
}

void TestOathProtocol::testRefusesWrongFields()
{
    QFETCH(const QByteArray, listed);
    QFETCH(const QByteArray, calculated);

    QVERIFY(!OathProtocol::parseListResponse(QByteArray::fromHex(listed)));
    QVERIFY(!OathProtocol::parseListedNames(QByteArray::fromHex(listed)));
    QVERIFY(!OathProtocol::parseCalculateAllResponse(QByteArray::fromHex(calculated), 0));
}

/// If an answer ends too early, nothing is made up. An end between two entries is no different from a shorter list.
void TestOathProtocol::testAnswersCutOff()
{
    const auto isBeginning = [](const std::optional<QList<OathCredential>> &part, const std::optional<QList<OathCredential>> &whole) {
        return !part || (part->size() < whole->size() && std::ranges::equal(*part, whole->first(part->size()), {}, &OathCredential::originalName,
                                                                            &OathCredential::originalName));
    };
    const QByteArray list = QByteArray::fromHex("7205" "21" "61626301" "7205" "11" "64656600" "7204" "22" "676801");
    const auto listed = OathProtocol::parseListResponse(list);
    const auto listedWithProperties = OathProtocol::parseListResponse(list, true);
    QCOMPARE(listed->size(), 3);
    for (qsizetype size = 0; size < list.size(); ++size) {
        QVERIFY(isBeginning(OathProtocol::parseListResponse(list.first(size)), listed));
        QVERIFY(isBeginning(OathProtocol::parseListResponse(list.first(size), true), listedWithProperties));
        const auto names = OathProtocol::parseListedNames(list.first(size));
        QVERIFY(!names || names->size() < 3);
    }

    const QByteArray all = QByteArray::fromHex("7103616263" "7605064c93cf18" "7103646566" "770106" "71026768" "7c0108");
    const auto calculated = OathProtocol::parseCalculateAllResponse(all, 0);
    QCOMPARE(calculated->size(), 3);
    for (qsizetype size = 0; size < all.size(); ++size) {
        QVERIFY(isBeginning(OathProtocol::parseCalculateAllResponse(all.first(size), 0), calculated));
    }

    const QByteArray code = QByteArray::fromHex("7605064c93cf18");
    for (qsizetype size = 0; size < code.size(); ++size) {
        QCOMPARE(OathProtocol::parseCalculateResponse(code.first(size)), std::nullopt);
    }

    const QByteArray proof = QByteArray::fromHex("7514bbc897374e60c2739a9001c4613cd364112a1a5e");
    QCOMPARE(OathProtocol::parseValidateResponse(proof), proof.sliced(2));
    for (qsizetype size = 0; size < proof.size(); ++size) {
        QCOMPARE(OathProtocol::parseValidateResponse(proof.first(size)), std::nullopt);
    }

    const QByteArray selected = QByteArray::fromHex("790305040371080102030405060708" "7408a0a1a2a3a4a5a6a7");
    for (qsizetype size = 0; size < selected.size(); ++size) {
        const auto response = OathProtocol::parseSelectResponse(selected.first(size));
        QVERIFY(!response || (response->deviceId == QStringLiteral("0102030405060708") && response->challenge.isEmpty()));
    }
}

void TestOathProtocol::testErrors_data()
{
    using Kind = OathError::Kind;
    const CommandApdu select = OathProtocol::createSelectCommand();
    const CommandApdu validate = OathProtocol::createValidateCommand({}, {});
    const CommandApdu setCode = OathProtocol::createSetCodeCommand({}, {}, {});
    const CommandApdu calculate = OathProtocol::createCalculateCommand({}, {});
    const CommandApdu calculateAll = OathProtocol::createCalculateAllCommand({});
    const CommandApdu put{.instruction = 0x01};
    const CommandApdu remove = OathProtocol::createDeleteCommand({});

    QTest::addColumn<CommandApdu>("command");
    QTest::addColumn<quint16>("statusWord");
    QTest::addColumn<OathError>("error");
    const auto row = [](const char *name, const CommandApdu &command, quint16 statusWord, const OathError &error) {
        QTest::newRow(name) << command << statusWord << error;
    };
    row("no OATH application", select, 0x6A82, {Kind::NotSupported});
    row("wrong password", validate, 0x6A80, {Kind::WrongPassword});
    row("Nitrokey has no passwords", setCode, 0x6D00, {Kind::NotSupported});
    row("password was not understood", setCode, 0x6984, {Kind::Protocol, 0x6984});

    // A YubiKey only waits for a touch at CALCULATE, a Nitrokey also at the others
    row("code: not touched", calculate, 0x6982, {Kind::TouchTimeout});
    row("code: not touched, as U2F says it", calculate, 0x6985, {Kind::TouchTimeout});
    row("add: not touched", put, 0x6982, {Kind::TouchTimeout});
    row("delete: not touched", remove, 0x6982, {Kind::TouchTimeout});

    row("code: YubiKey does not have it", calculate, 0x6984, {Kind::NoSuchCredential});
    row("code: Nitrokey does not have it", calculate, 0x6A82, {Kind::NoSuchCredential});
    row("delete: YubiKey does not have it", remove, 0x6984, {Kind::NoSuchCredential});
    row("delete: Nitrokey does not have it", remove, 0x6A82, {Kind::NoSuchCredential});

    row("add: Nitrokey has it already", put, 0x6983, {Kind::AlreadyExists});
    row("add: full", put, 0x6A84, {Kind::KeyFull});
    row("add: wrong data", put, 0x6A80, {Kind::InvalidData});
    row("code: Nitrokey does not know SHA-512", calculate, 0x6A81, {Kind::NotSupported});

    row("memory failure", calculateAll, 0x6581, {Kind::Protocol, 0x6581});
    row("wrong data, but not ours", calculateAll, 0x6A80, {Kind::Protocol, 0x6A80});
}

void TestOathProtocol::testErrors()
{
    QFETCH(const CommandApdu, command);
    QFETCH(const quint16, statusWord);

    QTEST(OathProtocol::errorOf(command, statusWord), "error");
}

QTEST_GUILESS_MAIN(TestOathProtocol)
#include "test_oath_protocol.moc"
