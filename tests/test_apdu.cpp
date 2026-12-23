/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "daemon/oath/apdu.h"
#include "daemon/oath/tlv.h"

#include <QTest>

using namespace YubiKeyOath::Daemon;

/// Tests how commands and answers are written and read: the frame around them and the fields inside
class TestApdu : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testCommand_data()
    {
        QTest::addColumn<QByteArray>("data");
        QTest::addColumn<bool>("expectsData");
        QTest::addColumn<QByteArray>("bytes");
        // Without data, the last byte says how long the answer may be, and 0 stands for 256 bytes
        QTest::newRow("no data") << QByteArray() << false << QByteArray("0001020300");
        QTest::newRow("no data, answer") << QByteArray() << true << QByteArray("0001020300");
        QTest::newRow("data") << QByteArray("aabb") << false << QByteArray("0001020302aabb");
        QTest::newRow("data, answer") << QByteArray("aabb") << true << QByteArray("0001020302aabb00");
        QTest::newRow("most data") << QByteArray("cc").repeated(255) << false << "00010203ff" + QByteArray("cc").repeated(255);
    }

    void testCommand()
    {
        QFETCH(const QByteArray, data);
        QFETCH(const bool, expectsData);
        QFETCH(const QByteArray, bytes);
        const CommandApdu command{
            .instruction = 0x01, .p1 = 0x02, .p2 = 0x03, .data = QByteArray::fromHex(data), .expectsData = expectsData};

        QCOMPARE(command.toBytes().toHex(), bytes);
    }

    void testSelect()
    {
        QCOMPARE(CommandApdu::select(QByteArray::fromHex("a0000005272101")).toBytes().toHex(), "00a4040007a0000005272101");
    }

    void testResponse()
    {
        const auto success = ResponseApdu::fromBytes(QByteArray::fromHex("aabb9000"));
        QVERIFY(success);
        QCOMPARE(success->data.toHex(), "aabb");
        QVERIFY(success->isSuccess());

        const auto failure = ResponseApdu::fromBytes(QByteArray::fromHex("6982"));
        QVERIFY(failure);
        QCOMPARE(failure->data, QByteArray());
        QCOMPARE(failure->statusWord, 0x6982);
        QVERIFY(!failure->isSuccess());

        QVERIFY(!ResponseApdu::fromBytes(QByteArray::fromHex("90")));
        QVERIFY(!ResponseApdu::fromBytes(QByteArray()));
    }

    /// The limits of the three forms of a length (ISO 7816-4, 5.2.2.2)
    void testWritesFields_data()
    {
        QTest::addColumn<int>("size");
        QTest::addColumn<QByteArray>("start");
        QTest::newRow("0") << 0 << QByteArray("7100");
        QTest::newRow("127") << 127 << QByteArray("717f");
        QTest::newRow("128") << 128 << QByteArray("718180");
        QTest::newRow("255") << 255 << QByteArray("7181ff");
        QTest::newRow("256") << 256 << QByteArray("71820100");
    }

    void testWritesFields()
    {
        QFETCH(const int, size);
        QFETCH(const QByteArray, start);
        const QByteArray value(size, 'x');
        QByteArray data = "before";

        appendTlv(data, 0x71, value);

        QCOMPARE(data, "before" + QByteArray::fromHex(start) + value);
    }

    void testReadsFields()
    {
        QCOMPARE(parseTlvs(QByteArray()), QList<Tlv>());
        QCOMPARE(parseTlvs(QByteArray::fromHex("7102aabb 7400 7101cc")),
                 QList<Tlv>({{.tag = 0x71, .value = QByteArray::fromHex("aabb")}, {.tag = 0x74}, {.tag = 0x71, .value = QByteArray::fromHex("cc")}}));
        // Not the start of a longer length, as it would be in a command
        const QByteArray value(0x81, 'x');
        const QByteArray data = QByteArray::fromHex("7281") + value;
        QCOMPARE(parseTlvs(data), QList<Tlv>({{.tag = 0x72, .value = value}}));
    }

    void testRefusesFieldsCutOff()
    {
        const QByteArray data = QByteArray::fromHex("7102aabb7401cc");
        for (const int size : {1, 2, 3, 5, 6}) {
            QVERIFY2(!parseTlvs(data.first(size)), qPrintable(QString::number(size)));
        }
        QCOMPARE(parseTlvs(data.first(4))->size(), 1);
    }

    void testFindsFields()
    {
        const QList<Tlv> fields{{.tag = 0x71, .value = "first"}, {.tag = 0x71, .value = "second"}, {.tag = 0x74}};

        QCOMPARE(findTlv(fields, 0x71), "first");
        QCOMPARE(findTlv(fields, 0x74), QByteArray());
        QCOMPARE(findTlv(fields, 0x75), std::nullopt);
    }
};

QTEST_GUILESS_MAIN(TestApdu)
#include "test_apdu.moc"
