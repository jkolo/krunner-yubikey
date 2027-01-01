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
    // apduDescription
    void testApduDescription_KnownInstructions();
    void testApduDescription_UnknownInstruction();

    // safeApduInfo
    void testSafeApduInfo_ValidApdu();
    void testSafeApduInfo_SameInstruction();
    void testSafeApduInfo_TooShort();
};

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
