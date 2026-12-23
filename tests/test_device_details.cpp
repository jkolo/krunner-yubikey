/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>

#include "daemon/oath/device_details.h"
#include "helpers/outcome.h"
#include "mocks/virtual_yubikey.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

constexpr quint32 SERIAL_NUMBER = 12345678;
const QByteArray SERIAL = "020400bc614e";  // the same as a field of the Management application

constexpr quint8 SELECT = 0xA4;
constexpr quint8 READ_CONFIG = 0x1D;
constexpr quint8 GET_SERIAL_NUMBER = 0x01;

VirtualYubiKey makeKey(const Version &oathVersion)
{
    return VirtualYubiKey(QStringLiteral("1234567890abcdef"), oathVersion);
}

OathResult<DeviceDetails> readDetails(VirtualYubiKey &key, const Version &oathVersion)
{
    const auto send = [&key](const CommandApdu &command) -> OathResult<ResponseApdu> {
        return *ResponseApdu::fromBytes(key.processApdu(command.toBytes()));
    };
    return readYubiKeyDetails(send, oathVersion);
}

} // namespace

/// The expected details are what yubikit 5.9.2 makes of the same answers
class TestDeviceDetails : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testManagement_data()
    {
        QTest::addColumn<QList<QByteArray>>("pages");
        QTest::addColumn<Version>("firmware");
        QTest::addColumn<int>("formFactor");
        QTest::addColumn<quint32>("serialNumber");
        QTest::addColumn<QString>("model");
        const auto addRow = [](const char *name, const QList<QByteArray> &pages, const Version &firmware, int formFactor,
                               const char *model, quint32 serialNumber = SERIAL_NUMBER) {
            QTest::newRow(name) << pages << firmware << formFactor << serialNumber << QString::fromLatin1(model);
        };
        const Version version(5, 4, 3);

        addRow("5C NFC", {"0102033f0302033f" + SERIAL + "04010305030504030d02033f0e02033f"}, version, 3, "YubiKey 5C NFC");
        addRow("5 NFC", {"0102023f0302023f" + SERIAL + "04010105030501020d02023f0e02023f"}, Version(5, 1, 2), 1, "YubiKey 5 NFC");
        addRow("5 NFC with NFC switched off", {"0102033f" + SERIAL + "04010105030504030d02033f0e020000"}, version, 1, "YubiKey 5 NFC");
        addRow("5C without NFC", {"0102033f" + SERIAL + "0401030503050403"}, version, 3, "YubiKey 5C");
        addRow("5 Nano that only says it has NFC", {"0102033f" + SERIAL + "04010205030504030d02033f"}, version, 2, "YubiKey 5 Nano");
        addRow("5C Nano FIPS", {"0102033f" + SERIAL + "0401840503050403"}, version, 4, "YubiKey 5C Nano FIPS");
        addRow("5Ci", {"0102033f" + SERIAL + "0401050503050403"}, version, 5, "YubiKey 5Ci");
        addRow("two pages", {"0102023f0302023f" + SERIAL + "040103100101", "05030507010d02023f0e02023f"}, Version(5, 7, 1), 3,
               "YubiKey 5C NFC");
        addRow("no serial number", {"0102033f04010305030504030d02033f"}, version, 3, "YubiKey 5C NFC", 0);
        addRow("nothing but USB", {"01013f"}, version, 0, "YubiKey 5 NFC", 0);
        addRow("cut off", {"0102033f04010305030504"}, version, 0, "YubiKey 5 NFC", 0);
    }

    void testManagement()
    {
        QFETCH(const QList<QByteArray>, pages);
        VirtualYubiKey key = makeKey(Version(5, 4, 3));
        QList<QByteArray> bytes;
        for (const QByteArray &page : pages) {
            bytes.append(QByteArray::fromHex(page));
        }
        key.setManagementPages(bytes);

        const OathResult<DeviceDetails> details = readDetails(key, Version(5, 4, 3));

        QCOMPARE(outcome(details), "success");
        QTEST(details->firmwareVersion, "firmware");
        QTEST(int(details->formFactor), "formFactor");
        QTEST(details->serialNumber, "serialNumber");
        QTEST(details->model.name(), "model");
        QCOMPARE(key.commands(SELECT).first().toHex(), "00a4040008a000000527471117");
        QCOMPARE(key.commands(READ_CONFIG).first().toHex(), "001d000000");
    }

    /// The OTP application of a key only tells its version and its serial number
    void testOtp_data()
    {
        QTest::addColumn<Version>("oathVersion");
        QTest::addColumn<Version>("firmware");
        QTest::addColumn<QString>("model");
        QTest::newRow("NEO") << Version(0, 2, 1) << Version(3, 4, 0) << "YubiKey NEO";
        QTest::newRow("4 that does not know the command yet") << Version(4, 0, 1) << Version(4, 0, 1) << "YubiKey 4";
        QTest::newRow("5 without the Management application") << Version(5, 1, 2) << Version(5, 1, 2) << "YubiKey 5 NFC";
    }

    void testOtp()
    {
        QFETCH(const Version, oathVersion);
        QFETCH(const Version, firmware);
        VirtualYubiKey key = makeKey(oathVersion);
        key.setOtp(firmware, SERIAL_NUMBER);

        const OathResult<DeviceDetails> details = readDetails(key, oathVersion);

        QCOMPARE(outcome(details), "success");
        QCOMPARE(details->firmwareVersion, firmware);
        QCOMPARE(details->serialNumber, SERIAL_NUMBER);
        QTEST(details->model.name(), "model");
        QCOMPARE(key.commands(SELECT).last().toHex(), "00a4040007a0000005272001");
        QCOMPARE(key.commands(GET_SERIAL_NUMBER).first().toHex(), "0001100000");
    }

    /// The Management application would confuse it, and it could not answer anyway
    void testAsksNeoOnlyForOtp()
    {
        VirtualYubiKey key = makeKey(Version(0, 2, 1));
        key.setManagementPages({QByteArray::fromHex("0102033f")});

        const OathResult<DeviceDetails> details = readDetails(key, Version(0, 2, 1));

        QCOMPARE(outcome(details), "success");
        QCOMPARE(details->firmwareVersion, Version(3, 0, 0));  // yubikit guesses the same
        QCOMPARE(details->model.name(), "YubiKey NEO");
        QCOMPARE(details->serialNumber, 0U);
        QCOMPARE(key.commands(SELECT).size(), 1);
    }

    void testKeyThatTellsNothing()
    {
        VirtualYubiKey key = makeKey(Version(5, 4, 3));

        const OathResult<DeviceDetails> details = readDetails(key, Version(5, 4, 3));

        QCOMPARE(outcome(details), "success");
        QCOMPARE(details->isComplete, true);
        QCOMPARE(details->firmwareVersion, Version(5, 4, 3));
        QCOMPARE(details->serialNumber, 0U);
        QCOMPARE(details->formFactor, quint8(0));
    }

    void testKeyThatAlwaysAnnouncesAnotherPage()
    {
        VirtualYubiKey key = makeKey(Version(5, 7, 1));
        key.setManagementPages(QList<QByteArray>(256, QByteArray::fromHex(SERIAL + "0401030503050701100101")));

        const OathResult<DeviceDetails> details = readDetails(key, Version(5, 7, 1));

        QCOMPARE(outcome(details), "success");
        QCOMPARE(details->serialNumber, SERIAL_NUMBER);
        QCOMPARE(details->model.name(), "YubiKey 5C");
        QVERIFY(key.commands(READ_CONFIG).size() < 20);
    }

    void testLostAnswer_data()
    {
        QTest::addColumn<Version>("oathVersion");
        QTest::addColumn<int>("lost");
        QTest::addColumn<bool>("knowsModel");
        QTest::newRow("5: Management") << Version(5, 4, 3) << 0 << false;
        QTest::newRow("5: READ CONFIG") << Version(5, 4, 3) << 1 << false;
        QTest::newRow("NEO: OTP") << Version(0, 2, 1) << 0 << true;
        QTest::newRow("NEO: serial number") << Version(0, 2, 1) << 1 << true;
    }

    /// One bad exchange must not hide a key whose OATH application works
    void testLostAnswer()
    {
        QFETCH(const Version, oathVersion);
        QFETCH(int, lost);
        QFETCH(const bool, knowsModel);
        VirtualYubiKey key = makeKey(oathVersion);
        key.setManagementPages({QByteArray::fromHex(SERIAL + "040103")});
        key.setOtp(Version(3, 4, 0), SERIAL_NUMBER);
        const auto send = [&](const CommandApdu &command) -> OathResult<ResponseApdu> {
            if (lost-- == 0) {
                return std::unexpected(OathError{.kind = OathError::Kind::Pcsc, .code = 0x80100016});  // not transacted
            }
            return *ResponseApdu::fromBytes(key.processApdu(command.toBytes()));
        };

        const OathResult<DeviceDetails> details = readYubiKeyDetails(send, oathVersion);

        QCOMPARE(outcome(details), "success");
        QCOMPARE(details->isComplete, false);
        QCOMPARE(details->model.name(), knowsModel ? "YubiKey NEO" : "YubiKey 5 NFC");  // a guess without the form factor
    }

    void testKeyThatDisappears_data()
    {
        QTest::addColumn<Version>("oathVersion");
        QTest::addColumn<int>("answers");
        for (int answers = 0; answers < 2; ++answers) {
            QTest::addRow("5 after %d answers", answers) << Version(5, 4, 3) << answers;
            QTest::addRow("NEO after %d answers", answers) << Version(0, 2, 1) << answers;
        }
    }

    /// Otherwise the database would get details that are wrong
    void testKeyThatDisappears()
    {
        QFETCH(const Version, oathVersion);
        QFETCH(int, answers);
        VirtualYubiKey key = makeKey(oathVersion);
        key.setManagementPages({QByteArray::fromHex(SERIAL)});
        key.setOtp(oathVersion, SERIAL_NUMBER);

        const auto send = [&](const CommandApdu &command) -> OathResult<ResponseApdu> {
            if (answers-- == 0) {
                return std::unexpected(OathError{.kind = OathError::Kind::CardGone});
            }
            return *ResponseApdu::fromBytes(key.processApdu(command.toBytes()));
        };

        QCOMPARE(outcome(readYubiKeyDetails(send, oathVersion)), "CardGone");
    }
};

QTEST_GUILESS_MAIN(TestDeviceDetails)
#include "test_device_details.moc"
