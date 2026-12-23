/*
 * SPDX-FileCopyrightText: 2025 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "../src/daemon/utils/secure_logging.h"

#include <QtTest>

using namespace YubiKeyOath::Daemon;

/**
 * @brief Tests for SecureLogging utility functions
 *
 * Verifies that sensitive data is properly masked in log output.
 */
class TestSecureLogging : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // safeByteInfo
    void testSafeByteInfo_Empty();
    void testSafeByteInfo_NonEmpty();

    // maskSerial (quint32)
    void testMaskSerialInt_Zero();
    void testMaskSerialInt_ShortNumber();
    void testMaskSerialInt_LongNumber();

    // maskSerial (QString)
    void testMaskSerialString_Empty();
    void testMaskSerialString_Short();
    void testMaskSerialString_Long();

    // apduDescription
    void testApduDescription_KnownInstructions();
    void testApduDescription_UnknownInstruction();

    // safeApduInfo
    void testSafeApduInfo_ValidApdu();
    void testSafeApduInfo_SameInstruction();
    void testSafeApduInfo_TooShort();
};

void TestSecureLogging::testSafeByteInfo_Empty()
{
    QCOMPARE(SecureLogging::safeByteInfo(QByteArray()), "[0 bytes]");
}

void TestSecureLogging::testSafeByteInfo_NonEmpty()
{
    QByteArray data(16, 'x');
    const QString result = SecureLogging::safeByteInfo(data);
    QCOMPARE(result, "[16 bytes]");
    // Must NOT contain the actual data
    QVERIFY(!result.contains("x"));
}

void TestSecureLogging::testMaskSerialInt_Zero()
{
    QCOMPARE(SecureLogging::maskSerial(static_cast<quint32>(0)), "(none)");
}

void TestSecureLogging::testMaskSerialInt_ShortNumber()
{
    // <= 4 digits shown as-is
    QCOMPARE(SecureLogging::maskSerial(static_cast<quint32>(1234)), "1234");
}

void TestSecureLogging::testMaskSerialInt_LongNumber()
{
    // > 4 digits masked
    const QString result = SecureLogging::maskSerial(static_cast<quint32>(12345678));
    QCOMPARE(result, "****5678");
}

void TestSecureLogging::testMaskSerialString_Empty()
{
    QCOMPARE(SecureLogging::maskSerial(QString()), "(none)");
}

void TestSecureLogging::testMaskSerialString_Short()
{
    QCOMPARE(SecureLogging::maskSerial(QStringLiteral("1234")), "1234");
}

void TestSecureLogging::testMaskSerialString_Long()
{
    QCOMPARE(SecureLogging::maskSerial(QStringLiteral("12345678")), "****5678");
}

void TestSecureLogging::testApduDescription_KnownInstructions()
{
    QCOMPARE(SecureLogging::apduDescription(0xA1), "LIST");
    QCOMPARE(SecureLogging::apduDescription(0xA2), "CALCULATE");
    QCOMPARE(SecureLogging::apduDescription(0xA3), "VALIDATE");
    QCOMPARE(SecureLogging::apduDescription(0xA5), "SEND_REMAINING");
    QCOMPARE(SecureLogging::apduDescription(0x01), "PUT");
    QCOMPARE(SecureLogging::apduDescription(0x02), "DELETE");
    QCOMPARE(SecureLogging::apduDescription(0x03), "SET_CODE");
    QCOMPARE(SecureLogging::apduDescription(0x04), "RESET");
}

void TestSecureLogging::testApduDescription_UnknownInstruction()
{
    const QString result = SecureLogging::apduDescription(0xFF);
    QVERIFY(result.startsWith("CMD_0x"));
}

void TestSecureLogging::testSafeApduInfo_ValidApdu()
{
    // CLA=00, INS=A1 (LIST), P1=00, P2=00
    QByteArray apdu = QByteArray::fromHex("00A10000");
    QCOMPARE(SecureLogging::safeApduInfo(apdu), "LIST");
}

void TestSecureLogging::testSafeApduInfo_SameInstruction()
{
    QCOMPARE(SecureLogging::safeApduInfo(QByteArray::fromHex("00A4040007A0000005272101")), "SELECT");
    QCOMPARE(SecureLogging::safeApduInfo(QByteArray::fromHex("00A400010A74080000000000000001")), "CALCULATE_ALL");
}

void TestSecureLogging::testSafeApduInfo_TooShort()
{
    QByteArray apdu = QByteArray::fromHex("00A1");
    const QString result = SecureLogging::safeApduInfo(apdu);
    QVERIFY(result.contains("invalid"));
}

QTEST_MAIN(TestSecureLogging)
#include "test_secure_logging.moc"
