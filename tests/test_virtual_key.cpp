/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_yubikey.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QTest>
#include <QtEndian>

#include <memory>

using namespace YubiKeyOath::Shared;

namespace {

const QString ID = QStringLiteral("1234567890abcdef");

QByteArray hex(const QByteArray &text)
{
    return QByteArray::fromHex(text).toHex();
}

/// Sends a command that allows an answer of 256 bytes, unless it is written out in full
QByteArray send(VirtualOathDevice &key, const QByteArray &header, const QByteArray &data = {})
{
    QByteArray command = QByteArray::fromHex(header);
    if (command.size() == 4) {
        const QByteArray bytes = QByteArray::fromHex(data);
        if (!bytes.isEmpty()) {
            command += static_cast<char>(bytes.size()) + bytes;
        }
        command += '\0';
    }
    return key.processApdu(command).toHex();
}

QByteArray hmac(const QByteArray &hexKey, const QByteArray &hexMessage)
{
    return QMessageAuthenticationCode::hash(QByteArray::fromHex(hexMessage), QByteArray::fromHex(hexKey),
                                            QCryptographicHash::Sha1).toHex();
}

QByteArray select(VirtualOathDevice &key)
{
    return send(key, "00a4 0400", "a0000005272101");
}

} // namespace

/**
 * @brief Checks the emulated keys against the specifications
 *
 * The tests of the daemon trust them. That is why the bytes in here come from the RFCs, Yubico's
 * description of the protocol and the source code of Nitrokey 3, and not from the daemon.
 */
class TestVirtualKey : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    /// RFC 4226, appendix D
    void testHotp_data() { addKeys(); }
    void testHotp()
    {
        QFETCH(const std::shared_ptr<VirtualOathDevice>, key);
        key->addAccount({.name = "a", .type = OathType::HOTP});
        select(*key);

        for (const char *value : {"4c93cf18", "41397eea", "082fef30", "66ef7655", "61c5938a",
                                  "33c083d4", "7256c032", "04e5b397", "2823443f", "2679dc69"}) {
            QCOMPARE(send(*key, "00a2 0001", "7101 61 7400"), hex(QByteArray("7605 06") + value + "9000"));
        }
        QCOMPARE(key->account("a")->counter, 10u);
    }

    /// RFC 6238, appendix B
    void testTotp_data()
    {
        QTest::addColumn<quint64>("time");
        QTest::addColumn<QByteArrayList>("codes");
        const auto addRow = [](quint64 time, const QByteArrayList &codes) {
            QTest::addRow("%llu", time) << time << codes;
        };
        addRow(59, {"94287082", "46119246", "90693936"});
        addRow(1111111109, {"07081804", "68084774", "25091201"});
        addRow(1111111111, {"14050471", "67062674", "99943326"});
        addRow(1234567890, {"89005924", "91819424", "93441116"});
        addRow(2000000000, {"69279037", "90698825", "38618901"});
        addRow(20000000000, {"65353130", "77737706", "47863826"});
    }

    void testTotp()
    {
        QFETCH(const quint64, time);
        QFETCH(const QByteArrayList, codes);
        const QByteArray secret = QByteArray("1234567890").repeated(7);
        VirtualYubiKey key(ID);
        key.addAccount({.name = "1", .secret = secret.left(20), .algorithm = OathAlgorithm::SHA1, .digits = 8});
        key.addAccount({.name = "2", .secret = secret.left(32), .algorithm = OathAlgorithm::SHA256, .digits = 8});
        key.addAccount({.name = "3", .secret = secret.left(64), .algorithm = OathAlgorithm::SHA512, .digits = 8});
        select(key);

        const QByteArray challenge = "7408" + QByteArray::number(time / 30, 16).rightJustified(16, '0');
        for (int i = 0; i < 3; ++i) {
            const QByteArray name = QByteArray::number(0x31 + i, 16);
            const QByteArray answer = QByteArray::fromHex(send(key, "00a2 0001", "7101" + name + challenge));

            QCOMPARE(answer.left(3).toHex(), "760508");
            QCOMPARE(QByteArray::number(qFromBigEndian<quint32>(answer.mid(3, 4).constData()) % 100000000).rightJustified(8, '0'),
                     codes.at(i));
        }
    }

    void testSelect()
    {
        VirtualYubiKey yubiKey(ID, Version(5, 7, 1));
        QCOMPARE(select(yubiKey), hex("7903 050701 7108 1234567890abcdef 9000"));
        QCOMPARE(send(yubiKey, "00a4 0400 07 a0000005272101"), select(yubiKey));

        VirtualNitrokey nitrokey(ID, Version(4, 13, 0), 0x01020304);
        QCOMPARE(select(nitrokey), hex("7903 040d00 7108 1234567890abcdef 8f04 01020304 9000"));
        // It only tells how long the answer is if the command does not say how long it may be
        QCOMPARE(send(nitrokey, "00a4 0400 07 a0000005272101"), "6115");
        QCOMPARE(send(nitrokey, "00c0 0000"), hex("7903 040d00 7108 1234567890abcdf0 8f04 01020304 9000"));

        VirtualNitrokey oldNitrokey(ID, Version(4, 10, 0));
        QCOMPARE(select(oldNitrokey), hex("7903 040a00 7108 1234567890abcdef 9000"));
        QCOMPARE(select(oldNitrokey), hex("7903 040a00 7108 1234567890abcdf0 9000"));

        nitrokey.setPin();
        QCOMPARE(select(nitrokey), hex("7903 040d00 8201 08 8f04 01020304 9000"));
        oldNitrokey.setPin();
        QCOMPARE(select(oldNitrokey), hex("7903 040a00 8201 08 9000"));
    }

    void testNeedsSelect()
    {
        VirtualYubiKey yubiKey(ID);
        QCOMPARE(send(yubiKey, "00a1 0000"), "6d00");
        select(yubiKey);
        QCOMPARE(send(yubiKey, "00a1 0000"), "9000");
        QCOMPARE(send(yubiKey, "00a4 0400", "a000000527471117"), "6a82");
        QCOMPARE(send(yubiKey, "00a1 0000"), "6d00");
        select(yubiKey);
        yubiKey.reset();
        QCOMPARE(send(yubiKey, "00a1 0000"), "6d00");

        VirtualNitrokey nitrokey(ID);
        QCOMPARE(send(nitrokey, "00a1 0000"), "6a82");
        select(nitrokey);
        QCOMPARE(send(nitrokey, "00a1 0000"), "9000");
    }

    void testMalformedCommands()
    {
        VirtualYubiKey key(ID);
        select(key);
        QCOMPARE(send(key, "00a100"), "6700");
        QCOMPARE(send(key, "00a1 0000 02 01"), "6700");
        QCOMPARE(send(key, "00a1 0000 01 01 00 00"), "6700");
        QCOMPARE(send(key, "80a1 0000"), "6e00");
        QCOMPARE(send(key, "00a1 0100"), "6a86");
        QCOMPARE(send(key, "00ff 0000"), "6d00");
    }

    void testPassword()
    {
        // PBKDF2-HMAC-SHA1 of "password" with the ID as salt, 1000 rounds, calculated with Python
        const QByteArray passwordKey = "2e2b46607f1d134ab00d3804ccd702fd";
        const QByteArray ownChallenge = "0102030405060708";
        VirtualYubiKey key(ID);
        select(key);
        QCOMPARE(send(key, "00a3 0000", "7514" + hmac(passwordKey, ownChallenge) + "7408" + ownChallenge), "6984");

        const QByteArray newPassword = "7311 21" + passwordKey + "7408" + ownChallenge + "7514";
        QCOMPARE(send(key, "0003 0000", newPassword + hmac(passwordKey, "00")), "6984");
        QVERIFY(key.hasPassword(QString()));
        QCOMPARE(send(key, "0003 0000", newPassword + hmac(passwordKey, ownChallenge)), "9000");
        QVERIFY(key.hasPassword(QStringLiteral("password")));
        QCOMPARE(send(key, "00a1 0000"), "9000");  // stays unlocked

        const QByteArray selected = select(key);
        QVERIFY(selected.startsWith(hex("7903 050403 7108 1234567890abcdef 7408")));
        QVERIFY(selected.endsWith("7b01019000"));
        QCOMPARE(send(key, "00a1 0000"), "6982");
        const QByteArray response = hmac(passwordKey, selected.mid(34, 16));
        QCOMPARE(send(key, "00a3 0000", "7514" + hmac(passwordKey, "00") + "7408" + ownChallenge), "6a80");
        QCOMPARE(send(key, "00a3 0000", "7514" + response + "7408" + ownChallenge),
                 "7514" + hmac(passwordKey, ownChallenge) + "9000");
        QCOMPARE(send(key, "00a1 0000"), "9000");

        QCOMPARE(send(key, "0003 0000", "7300"), "9000");
        QVERIFY(key.hasPassword(QString()));
    }

    void testList()
    {
        VirtualYubiKey yubiKey(ID);
        yubiKey.addAccount({.name = "t"});
        yubiKey.addAccount({.name = "h", .type = OathType::HOTP, .algorithm = OathAlgorithm::SHA256});
        select(yubiKey);
        QCOMPARE(send(yubiKey, "00a1 0000"), hex("7202 21 74  7202 12 68  9000"));

        // The number after the name says whether the account needs a touch
        for (const Version &version : {Version(4, 10, 0), Version(4, 11, 0)}) {
            VirtualNitrokey nitrokey(ID, version);
            nitrokey.addAccount({.name = "t"});
            nitrokey.addAccount({.name = "h", .type = OathType::HOTP, .touch = true});
            select(nitrokey);
            const QByteArray withoutTouch = hex("7202 21 74  7202 11 68  9000");
            QCOMPARE(send(nitrokey, "00a1 0000"), withoutTouch);
            QCOMPARE(send(nitrokey, "00a1 0000", "01"),
                     version < Version(4, 11, 0) ? withoutTouch : hex("7203 21 74 00  7203 11 68 01  9000"));
        }
    }

    void testCalculateAll()
    {
        VirtualYubiKey key(ID);
        key.addAccount({.name = "t"});
        key.addAccount({.name = "h", .type = OathType::HOTP});
        key.addAccount({.name = "b", .digits = 8, .touch = true});
        select(key);

        QCOMPARE(send(key, "00a4 0001", "7408 0000000000000001"),
                 hex("7101 74 7605 06 41397eea  7101 68 7701 06  7101 62 7c01 08  9000"));
        QCOMPARE(key.account("h")->counter, 0u);
    }

    void testPut_data() { addKeys(); }
    void testPut()
    {
        QFETCH(const std::shared_ptr<VirtualOathDevice>, key);
        select(*key);

        QCOMPARE(send(*key, "0001 0000", "7101 61  7310 12 08 0102030405060708090a0b0c0d0e  7802  7a04 00000005"), "9000");

        const std::optional<VirtualAccount> account = key->account("a");
        QVERIFY(account);
        QCOMPARE(account->secret.toHex(), "0102030405060708090a0b0c0d0e");
        QCOMPARE(account->type, OathType::HOTP);
        QCOMPARE(account->algorithm, OathAlgorithm::SHA256);
        QCOMPARE(account->digits, 8);
        QVERIFY(account->touch);
        QCOMPARE(account->counter, 5u);
        QCOMPARE(send(*key, "0001 0000", "7101 61  7310 21 06 0102030405060708090a0b0c0d0e  780102"), "6a80");
        QCOMPARE(send(*key, "0001 0000", "7101 61  7310 24 06 0102030405060708090a0b0c0d0e"), "6a80");
    }

    void testPutChecksOfYubiKey()
    {
        VirtualYubiKey key(ID);
        select(key);
        const QByteArray secret = "0102030405060708090a0b0c0d0e";
        QCOMPARE(send(key, "0001 0000", "7101 61  730f 21 06 " + secret.chopped(2)), "6a80");
        QCOMPARE(send(key, "0001 0000", "7101 61  7310 21 05 " + secret), "6a80");
        QCOMPARE(send(key, "0001 0000", "7101 61  7310 31 06 " + secret), "6a80");
        QCOMPARE(send(key, "0001 0000", "7100  7310 21 06 " + secret), "6a80");
        QCOMPARE(send(key, "0001 0000", "7141 " + QByteArray("61").repeated(65) + " 7310 21 06 " + secret), "6a80");
        QCOMPARE(send(key, "0001 0000", "7101 61  7343 21 06 " + QByteArray("01").repeated(65)), "6a80");
        QCOMPARE(send(key, "0001 0000", "7101 61  7343 23 06 " + QByteArray("01").repeated(65)), "9000");
    }

    void testSameNameTwice()
    {
        const QByteArray account = "7101 61  7310 21 06 0102030405060708090a0b0c0d0e";
        VirtualYubiKey yubiKey(ID);
        VirtualNitrokey oldNitrokey(ID, Version(4, 12, 0));
        VirtualNitrokey nitrokey(ID, Version(4, 13, 0));
        for (VirtualOathDevice *key : std::initializer_list<VirtualOathDevice *>{&yubiKey, &oldNitrokey, &nitrokey}) {
            key->addAccount({.name = "a"});
            select(*key);
            QCOMPARE(send(*key, "0001 0000", account), key == &nitrokey ? "6983" : "9000");
        }
    }

    void testBeginningOfAnotherName_data()
    {
        QTest::addColumn<Version>("firmware");
        QTest::addColumn<bool>("overwrites");
        QTest::newRow("4.0.0") << Version(4, 0, 0) << false;
        QTest::newRow("4.0.1") << Version(4, 0, 1) << true;
        QTest::newRow("4.3.4") << Version(4, 3, 4) << true;
        QTest::newRow("4.3.5") << Version(4, 3, 5) << false;
    }

    /// The versions for which ykman refuses such a name (ykman/_cli/oath.py)
    void testBeginningOfAnotherName()
    {
        QFETCH(const Version, firmware);
        QFETCH(const bool, overwrites);
        VirtualYubiKey key(ID, firmware);
        key.addAccount({.name = "ab"});
        select(key);

        QCOMPARE(send(key, "0001 0000", "7101 61  7310 21 06 0102030405060708090a0b0c0d0e"), "9000");

        QVERIFY(key.account("a"));
        QCOMPARE(key.account("ab").has_value(), !overwrites);
    }

    void testResetOfYubiKey()
    {
        VirtualYubiKey key(ID);
        key.setPassword(QStringLiteral("password"));
        key.addAccount({.name = "a"});
        select(key);

        key.resetOath(QStringLiteral("fedcba0987654321"));

        QCOMPARE(send(key, "00a4 0001", "7408 0000000000000001"), "6d00");  // not selected any more
        QCOMPARE(select(key), hex("7903 050403 7108 fedcba0987654321 9000"));
        QVERIFY(!key.account("a"));
    }

    void testDelete()
    {
        VirtualYubiKey yubiKey(ID);
        yubiKey.addAccount({.name = "a", .touch = true});
        yubiKey.setTouch([] { return false; });
        select(yubiKey);
        QCOMPARE(send(yubiKey, "0002 0000", "7101 61"), "9000");
        QVERIFY(!yubiKey.account("a"));
        QCOMPARE(send(yubiKey, "0002 0000", "7101 61"), "6984");

        // This one always wants to be touched
        VirtualNitrokey nitrokey(ID);
        nitrokey.addAccount({.name = "a"});
        nitrokey.setTouch([] { return false; });
        select(nitrokey);
        QCOMPARE(send(nitrokey, "0002 0000", "7101 61"), "6982");
        QVERIFY(nitrokey.account("a"));
        nitrokey.setTouch({});
        QCOMPARE(send(nitrokey, "0002 0000", "7101 61"), "9000");
        QCOMPARE(send(nitrokey, "0002 0000", "7101 61"), "6a82");
    }

    void testTouch()
    {
        VirtualYubiKey yubiKey(ID);
        VirtualNitrokey nitrokey(ID);
        for (VirtualOathDevice *key : std::initializer_list<VirtualOathDevice *>{&yubiKey, &nitrokey}) {
            key->addAccount({.name = "a", .touch = true});
            bool touched = false;
            // The key must not be locked while it waits
            key->setTouch([key, &touched] { return key->account("a") && touched; });
            select(*key);

            QCOMPARE(send(*key, "00a2 0001", "7101 61 7408 0000000000000001"), "6982");
            touched = true;
            QCOMPARE(send(*key, "00a2 0001", "7101 61 7408 0000000000000001"), hex("7605 06 41397eea 9000"));
            QCOMPARE(send(*key, "00a2 0001", "7101 62 7400"), key == &yubiKey ? "6984" : "6a82");
        }
        nitrokey.setTouch([] { return false; });
        QCOMPARE(send(nitrokey, "0001 0000", "7101 62  7310 21 06 0102030405060708090a0b0c0d0e  7802"), "6982");
        QVERIFY(!nitrokey.account("b"));
    }

    void testLongAnswers()
    {
        VirtualYubiKey yubiKey(ID);
        VirtualNitrokey nitrokey(ID);
        for (VirtualOathDevice *key : std::initializer_list<VirtualOathDevice *>{&yubiKey, &nitrokey}) {
            QByteArray list;
            for (char letter = 'a'; letter < 'k'; ++letter) {
                const QByteArray name(60, letter);
                key->addAccount({.name = name});
                list += "723d21" + name.toHex();
            }
            select(*key);
            const QByteArray next = key == &yubiKey ? "00a5 0000" : "00c0 0000";

            QCOMPARE(send(*key, "00a1 0000"), list.mid(0, 512) + "6100");
            QCOMPARE(send(*key, next), list.mid(512, 512) + "6176");
            QCOMPARE(send(*key, next), list.mid(1024) + "9000");
        }

        // The command of the YubiKey only makes a Nitrokey forget the rest
        QVERIFY(send(nitrokey, "00a1 0000").endsWith("6100"));
        QCOMPARE(send(nitrokey, "00a5 0000"), "6985");
        QCOMPARE(send(nitrokey, "00c0 0000"), "6f00");
    }

    void testLimitsOfNitrokey()
    {
        VirtualNitrokey key(ID);
        key.addAccount({.name = "a", .algorithm = OathAlgorithm::SHA512});
        key.addAccount({.name = "p", .type = static_cast<OathType>(0xF)});  // a saved password
        select(key);
        QCOMPARE(send(key, "0003 0000", "7300"), "6d00");
        QCOMPARE(send(key, "00a3 0000", "7500 7400"), "6d00");
        QCOMPARE(send(key, "00a4 0001", "7408 0000000000000001"), "6d00");
        QCOMPARE(send(key, "00a2 0001", "7101 61 7408 0000000000000001"), "6a81");
        QCOMPARE(send(key, "00a2 0001", "7101 70 7408 0000000000000001"), "6985");
        QCOMPARE(send(key, "00a1 0000", "01"), hex("7203 23 61 00  7203 f1 70 00  9000"));
    }

    void testRemembersCommands()
    {
        VirtualYubiKey key(ID);
        select(key);
        send(key, "00a1 0000");

        QCOMPARE(key.commands(0xA1), QByteArrayList{QByteArray::fromHex("00a1000000")});
        QCOMPARE(key.commands(0x01), QByteArrayList());
    }

private:
    static void addKeys()
    {
        QTest::addColumn<std::shared_ptr<VirtualOathDevice>>("key");
        QTest::newRow("YubiKey") << std::shared_ptr<VirtualOathDevice>(std::make_shared<VirtualYubiKey>(ID));
        QTest::newRow("Nitrokey") << std::shared_ptr<VirtualOathDevice>(std::make_shared<VirtualNitrokey>(ID));
    }
};

QTEST_GUILESS_MAIN(TestVirtualKey)
#include "test_virtual_key.moc"
