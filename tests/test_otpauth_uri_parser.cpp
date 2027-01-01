/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "daemon/utils/otpauth_uri_parser.h"
#include "shared/utils/base32.h"

#include <QTest>

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

class TestOtpauthUriParser : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testNames_data()
    {
        QTest::addColumn<QString>("uri");
        QTest::addColumn<QString>("issuer");
        QTest::addColumn<QString>("account");
        const auto addRow = [](const char *description, const QString &uri, const QString &issuer, const QString &account) {
            QTest::newRow(description) << uri << issuer << account;
        };

        // What parse_uri() of yubikit makes of them, if not noted otherwise
        addRow("usual", "otpauth://totp/Shop:alice@example.com?secret=JBSWY3DPEHPK3PXP&issuer=Shop", "Shop", "alice@example.com");
        addRow("plus is no space in the label", "otpauth://totp/A+B:alice+shop@example.com?secret=JBSWY3DPEHPK3PXP",
               "A+B", "alice+shop@example.com");
        addRow("plus is a space in a parameter", "otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP&issuer=Big+Corporation",
               "Big Corporation", "alice");
        addRow("encoded plus", "otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP&issuer=A%2BB", "A+B", "alice");
        addRow("ampersand in a parameter", "otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP&issuer=AT%26T", "AT&T", "alice");
        addRow("ampersand in the label", "otpauth://totp/AT%26T:alice?secret=JBSWY3DPEHPK3PXP", "AT&T", "alice");
        addRow("percent sign", "otpauth://totp/Shop:100%25?secret=JBSWY3DPEHPK3PXP&issuer=100%25", "100%", "100%");
        addRow("what looks encoded", "otpauth://totp/Shop:100%2525?secret=JBSWY3DPEHPK3PXP", "Shop", "100%25");
        addRow("reserved characters", "otpauth://totp/Shop:a%3Fb%23c%2Fd?secret=JBSWY3DPEHPK3PXP", "Shop", "a?b#c/d");
        addRow("other letters", "otpauth://totp/%C5%BB%C3%B3%C5%82%C4%87:u%C5%BCytkownik?secret=JBSWY3DPEHPK3PXP"
               "&issuer=%C5%BB%C3%B3%C5%82%C4%87", "Żółć", "użytkownik");
        addRow("second colon", "otpauth://totp/Shop:a:b?secret=JBSWY3DPEHPK3PXP", "Shop", "a:b");
        addRow("empty parameter", "otpauth://totp/Shop:alice%20smith?secret=JBSWY3DPEHPK3PXP&issuer=", "Shop", "alice smith");
        addRow("upper case", "OTPAUTH://TOTP/Shop:alice?secret=JBSWY3DPEHPK3PXP", "Shop", "alice");
        addRow("white space around it", " otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP\n", "Shop", "alice");
        // Example of the specification, which allows spaces before the account. yubikit keeps them.
        addRow("space before the account", "otpauth://totp/Big%20Corporation%3A%20alice%40bigco.com?secret=JBSWY3DPEHPK3PXP"
               "&issuer=Big%20Corporation", "Big Corporation", "alice@bigco.com");
        // yubikit knows accounts without an issuer, but our dialog asks for one
        addRow("no issuer", "otpauth://totp/alice?secret=JBSWY3DPEHPK3PXP", "alice", "alice");
    }

    void testNames()
    {
        QFETCH(const QString, uri);

        const auto credential = OtpauthUriParser::parse(uri);

        QCOMPARE(problemOf(credential), QString());
        QTEST(credential->issuer, "issuer");
        QTEST(credential->account, "account");
        QCOMPARE(credential->name, credential->issuer + ":" + credential->account);
    }

    void testSecrets_data()
    {
        QTest::addColumn<QString>("secret");
        QTest::addColumn<QByteArray>("bytes");
        const QByteArray bytes = QByteArray::fromHex("48656c6c6f21deadbeef");
        QTest::newRow("usual") << "JBSWY3DPEHPK3PXP" << bytes;
        QTest::newRow("lower case, in groups") << "jbsw%20y3dp%20ehpk%203pxp" << bytes;
        QTest::newRow("in groups, as in a form") << "JBSW+Y3DP+EHPK+3PXP" << bytes;
        QTest::newRow("with padding") << "JBSWY3DPEHPK3PXPJA%3D%3D%3D%3D%3D%3D" << bytes + "H";
    }

    void testSecrets()
    {
        QFETCH(const QString, secret);

        const auto credential = OtpauthUriParser::parse("otpauth://totp/Shop:alice?secret=" + secret);

        QCOMPARE(problemOf(credential), QString());
        QTEST(decodeBase32(credential->secret), "bytes");
    }

    void testParameters()
    {
        const auto usual = OtpauthUriParser::parse("otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP");
        QCOMPARE(problemOf(usual), QString());
        QCOMPARE(usual->type, OathType::TOTP);
        QCOMPARE(usual->algorithm, OathAlgorithm::SHA1);
        QCOMPARE(usual->digits, 6);
        QCOMPARE(usual->period, 30);

        const auto totp = OtpauthUriParser::parse("otpauth://totp/Shop:alice?secret=JBSWY3DPEHPK3PXP&period=60&algorithm=SHA512&digits=7");
        QCOMPARE(problemOf(totp), QString());
        QCOMPARE(totp->type, OathType::TOTP);
        QCOMPARE(totp->algorithm, OathAlgorithm::SHA512);
        QCOMPARE(totp->digits, 7);
        QCOMPARE(totp->period, 60);

        const auto hotp = OtpauthUriParser::parse("otpauth://hotp/Shop:alice?secret=JBSWY3DPEHPK3PXP&digits=8&counter=5&algorithm=sha256");
        QCOMPARE(problemOf(hotp), QString());
        QCOMPARE(hotp->type, OathType::HOTP);
        QCOMPARE(hotp->algorithm, OathAlgorithm::SHA256);
        QCOMPARE(hotp->digits, 8);
        QCOMPARE(hotp->counter, 5U);
    }

    void testRefuses_data()
    {
        QTest::addColumn<QString>("uri");
        QTest::addColumn<QString>("problem");
        QTest::newRow("other address") << "https://example.com/totp/Shop:alice?secret=JBSWY3DPEHPK3PXP" << "URI must start with otpauth://";
        QTest::newRow("other type") << "otpauth://steam/Shop:alice?secret=JBSWY3DPEHPK3PXP" << "Type must be 'totp' or 'hotp'";
        QTest::newRow("no label") << "otpauth://totp/?secret=JBSWY3DPEHPK3PXP" << "Label (account name) is required";
        QTest::newRow("no secret") << "otpauth://totp/Shop:alice?issuer=Shop" << "Secret parameter is required";
        QTest::newRow("wrong secret") << "otpauth://totp/Shop:alice?secret=JBSW!3DP" << "Secret must be valid Base32 (A-Z, 2-7)";
        QTest::newRow("other algorithm") << "otpauth://totp/Shop:alice?secret=JBSWY3DP&algorithm=MD5"
                                         << "Invalid algorithm (must be SHA1, SHA256, or SHA512)";
        QTest::newRow("too few digits") << "otpauth://totp/Shop:alice?secret=JBSWY3DP&digits=5" << "Invalid digits (must be 6, 7, or 8)";
        QTest::newRow("no period") << "otpauth://totp/Shop:alice?secret=JBSWY3DP&period=0" << "Invalid period (must be positive integer)";
        QTest::newRow("no counter") << "otpauth://hotp/Shop:alice?secret=JBSWY3DP" << "Counter parameter is required for HOTP";
        QTest::newRow("wrong counter") << "otpauth://hotp/Shop:alice?secret=JBSWY3DP&counter=-1" << "Invalid counter value";
        QTest::newRow("counter too high") << "otpauth://hotp/Shop:alice?secret=JBSWY3DP&counter=3000000000" << "Invalid counter value";
    }

    void testRefuses()
    {
        QFETCH(const QString, uri);

        const auto credential = OtpauthUriParser::parse(uri);

        QTEST(problemOf(credential), "problem");
    }

private:
    static QString problemOf(const std::expected<OathCredentialData, QString> &credential)
    {
        return credential ? QString() : credential.error();
    }
};

QTEST_GUILESS_MAIN(TestOtpauthUriParser)

#include "test_otpauth_uri_parser.moc"
