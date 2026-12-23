/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDBusConnection>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QSignalSpy>
#include <QTest>

#include <memory>

#include <winscard.h>

#include "daemon/oath/oath_device.h"
#include "daemon/services/oath_service.h"
#include "daemon/storage/oath_database.h"
#include "helpers/daemon_test.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"
#include "shared/types/device_state.h"
#include "shared/utils/version.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

using Key = std::shared_ptr<VirtualOathDevice>;

const QString OTHER_READER = QStringLiteral("Some NFC reader 00 00");

constexpr quint32 SERIAL_NUMBER = 12345678;
constexpr quint32 NITROKEY_SERIAL_NUMBER = 0x218A715F;
const QString NITROKEY_ID = QStringLiteral("00000000218a715f");
constexpr quint32 NITROKEY_3 = 0x83000000;
/// Before firmware 1.5, a Nitrokey does not tell which one it is
const QString OLD_NITROKEY_ID = QStringLiteral("4e6974726f6b6579");

/// What a real YubiKey 5C NFC with firmware 5.4.3 tells, except for the serial number
const QByteArray YUBIKEY_5C_NFC = QByteArray::fromHex("0102033f 0302033f 020400bc614e 040103 0503050403 0d02033f 0e02033f");

/// Codes that version 2.6.0 stored for a Nitrokey 3, depending on what it guessed: 3A, 3C, with NFC, Mini
constexpr quint32 GUESSED_CODES[] = {0x0100010F, 0x0100090F, 0x0200020F, 0x02000A0F, 0x0400010F, 0x0500020F};

} // namespace

/// Tests what the daemon finds out about a key and tells its clients
class TestKeyModels : public DaemonTest
{
    Q_OBJECT

private Q_SLOTS:
    void testRecognizesKey_data()
    {
        QTest::addColumn<Key>("key");
        QTest::addColumn<QString>("reader");
        QTest::addColumn<QString>("model");
        QTest::addColumn<quint32>("code");
        QTest::addColumn<quint32>("serialNumber");

        // The first three are keys that somebody uses. A new code would also give them a new name.
        const auto yubiKey5C = std::make_shared<VirtualYubiKey>(KEY_ID);
        yubiKey5C->setManagementPages({YUBIKEY_5C_NFC});  // but OTP is switched off, which is what most people do
        QTest::newRow("YubiKey 5C NFC") << Key(yubiKey5C) << READER << "YubiKey 5C NFC" << 0x01000AFFU << SERIAL_NUMBER;
        const auto neo = std::make_shared<VirtualYubiKey>(KEY_ID, Version(0, 2, 1));
        neo->setOtp(Version(3, 4, 0), SERIAL_NUMBER);
        QTest::newRow("YubiKey NEO") << Key(neo) << QStringLiteral("Yubico Yubikey NEO OTP+U2F+CCID 00 00")
                                     << "YubiKey NEO" << 0x100009FEU << SERIAL_NUMBER;
        const auto withoutDetails = std::make_shared<VirtualYubiKey>(KEY_ID, Version(5, 1, 2));
        withoutDetails->setOtp(Version(5, 1, 2), SERIAL_NUMBER);
        QTest::newRow("YubiKey 5 NFC that tells little") << Key(withoutDetails) << READER
                                                         << "YubiKey 5 NFC" << 0x010009FFU << SERIAL_NUMBER;

        const auto nitrokey = [](const Version &application) -> Key {
            return std::make_shared<VirtualNitrokey>(KEY_ID, application);
        };
        for (const Version &application : {Version(4, 14, 0), Version(4, 13, 0), Version(4, 11, 0)}) {
            const QByteArray version = application.toString().toLatin1();
            QTest::addRow("Nitrokey with version %s", version.constData())
                << nitrokey(application) << NITROKEY_READER << "Nitrokey 3" << NITROKEY_3 << NITROKEY_SERIAL_NUMBER;
            QTest::addRow("Nitrokey with version %s, on a reader", version.constData())
                << nitrokey(application) << OTHER_READER << "Nitrokey 3" << NITROKEY_3 << NITROKEY_SERIAL_NUMBER;
        }
        QTest::newRow("Nitrokey that tells no serial number")
            << nitrokey(Version(4, 10, 0)) << NITROKEY_READER << "Nitrokey 3" << NITROKEY_3 << 0U;
        QTest::newRow("Nitrokey that tells no serial number, on a reader")
            << nitrokey(Version(4, 10, 0)) << OTHER_READER << "Nitrokey 3" << NITROKEY_3 << 0U;
    }

    void testRecognizesKey()
    {
        QFETCH(const Key, key);
        QFETCH(const QString, reader);
        QFETCH(const quint32, serialNumber);
        const QString path = pathOf(OLD_NITROKEY_ID, serialNumber);

        VirtualPcsc::plugIn(reader, key);

        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));
        QTEST(propertyOf(path, "DeviceModel").toString(), "model");
        QTEST(propertyOf(path, "DeviceModelCode").toUInt(), "code");
        QCOMPARE(propertyOf(path, "SerialNumber").toUInt(), serialNumber);
        QTRY_COMPARE(state(path), DeviceState::Ready);
    }

    void testKnowsUnpluggedNitrokey_data()
    {
        QTest::addColumn<quint32>("storedCode");
        for (const quint32 code : GUESSED_CODES) {
            QTest::addRow("0x%08X", code) << code;
        }
        QTest::newRow("today's code") << NITROKEY_3;
    }

    /// Some of the codes of version 2.6.0 are also those of a YubiKey 5
    void testKnowsUnpluggedNitrokey()
    {
        QFETCH(const quint32, storedCode);
        storeKey(NITROKEY_ID, "Work", storedCode, NITROKEY_SERIAL_NUMBER);

        const QString path = pathOf(NITROKEY_ID, NITROKEY_SERIAL_NUMBER);
        QCOMPARE(propertyOf(path, "DeviceModel").toString(), "Nitrokey 3");
        QCOMPARE(propertyOf(path, "DeviceModelCode").toUInt(), NITROKEY_3);
    }

    void testNamesNitrokeyWithoutGuessing_data()
    {
        QTest::addColumn<QString>("storedName");
        QTest::addColumn<QString>("name");
        const QString name = QStringLiteral("Nitrokey 3 - 562721119");
        QTest::newRow("name that version 2.6.0 has chosen") << "Nitrokey 3C NFC - 562721119" << name;
        QTest::newRow("name of today") << name << name;
        QTest::newRow("own name") << "Nitrokey at work" << "Nitrokey at work";
    }

    void testNamesNitrokeyWithoutGuessing()
    {
        QFETCH(const QString, storedName);
        QFETCH(const QString, name);
        storeKey(NITROKEY_ID, storedName, 0x02000A0F, NITROKEY_SERIAL_NUMBER);
        const QString path = pathOf(NITROKEY_ID, NITROKEY_SERIAL_NUMBER);
        QCOMPARE(propertyOf(path, "Name").toString(), storedName);

        VirtualPcsc::plugIn(NITROKEY_READER, std::make_shared<VirtualNitrokey>(KEY_ID));

        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(propertyOf(path, "Name").toString(), name);
    }

    /// For example because its owner has switched off the applications that tell more
    void testKeepsWhatKeyDoesNotTellAnyMore()
    {
        const QString path = pathOf(KEY_ID, SERIAL_NUMBER);
        storeKey(KEY_ID, "YubiKey 5C NFC - 12345678", 0x01000AFF, SERIAL_NUMBER);

        VirtualPcsc::plugIn(READER, std::make_shared<VirtualYubiKey>(KEY_ID));

        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(propertyOf(path, "Name").toString(), "YubiKey 5C NFC - 12345678");
        QCOMPARE(propertyOf(path, "DeviceModel").toString(), "YubiKey 5C NFC");
        QCOMPARE(propertyOf(path, "SerialNumber").toUInt(), SERIAL_NUMBER);
    }

    void testIgnoresFailedExchange_data()
    {
        QTest::addColumn<quint32>("serialNumber");
        QTest::addColumn<QByteArray>("lostCommand");
        for (const quint32 number : {0U, SERIAL_NUMBER}) {
            QTest::addRow("SELECT, serial number %u", number) << number << QByteArray::fromHex("00a4040008a000000527471117");
            QTest::addRow("READ CONFIG, serial number %u", number) << number << QByteArray::fromHex("001d");
        }
    }

    /// For example because of a bad contact. The key works, but the daemon knows less about it than before.
    void testIgnoresFailedExchange()
    {
        QFETCH(const quint32, serialNumber);
        QFETCH(const QByteArray, lostCommand);
        const QString path = pathOf(KEY_ID, serialNumber);
        storeKey(KEY_ID, "YubiKey 5C NFC", 0x01000AFF, serialNumber);
        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});
        VirtualPcsc::setErrorHook([lostCommand](const QByteArray &command) {
            return command.startsWith(lostCommand) ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS;
        });

        VirtualPcsc::plugIn(READER, key);

        QTRY_COMPARE(state(path), DeviceState::Ready);
        const auto check = [&path] {
            QCOMPARE(propertyOf(path, "Name").toString(), "YubiKey 5C NFC");
            QCOMPARE(propertyOf(path, "DeviceModel").toString(), "YubiKey 5C NFC");
            QCOMPARE(propertyOf(path, "FirmwareVersion").toString(), "5.1.2");
        };
        check();
        VirtualPcsc::unplug(READER);
        QTRY_COMPARE(state(path), DeviceState::Disconnected);
        stopDaemon();
        startDaemon();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));
        check();
    }

    /// "ykman oath reset" gives the key another ID. But it keeps its serial number, from which its path is made.
    void testFollowsKeyAfterReset_data()
    {
        QTest::addColumn<bool>("isPluggedIn");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("newName");
        for (const bool isPluggedIn : {true, false}) {
            const char *const when = isPluggedIn ? "plugged in" : "away";
            const QString defaultName = QStringLiteral("YubiKey 5C NFC - 12345678");
            QTest::addRow("default name, %s", when) << isPluggedIn << defaultName << defaultName;
            QTest::addRow("own name, %s", when) << isPluggedIn << "Work" << "Work";
        }
    }

    void testFollowsKeyAfterReset()
    {
        QFETCH(const bool, isPluggedIn);
        QFETCH(const QString, name);
        QFETCH(const QString, newName);
        const QString path = pathOf(KEY_ID, SERIAL_NUMBER);
        storeKey(KEY_ID, name, 0x01000AFF, SERIAL_NUMBER);
        m_wallet->setPassword(QStringLiteral("yubikey_") + KEY_ID, "password");
        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});
        key->setPassword("password");
        key->addAccount({.name = "GitHub:user"});
        VirtualPcsc::plugIn(READER, key);
        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(propertyOf(path, "RequiresPassword").toBool(), true);

        const QString newId = QStringLiteral("fedcba0987654321");
        if (isPluggedIn) {
            key->resetOath(newId);
            VirtualPcsc::resetCard(READER, VirtualPcsc::Reset::PowerCut);
            service()->getDevice(KEY_ID)->updateCredentialCacheAsync();
        } else {
            VirtualPcsc::unplug(READER);
            QTRY_COMPARE(state(path), DeviceState::Disconnected);
            key->resetOath(newId);
            VirtualPcsc::plugIn(READER, key);
        }

        QTRY_COMPARE(propertyOf(path, "RequiresPassword").toBool(), false);
        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(propertyOf(path, "Name").toString(), newName);
        QVERIFY(service()->getDevice(newId));
        QCOMPARE(service()->listDevices().size(), 1);
        QTRY_COMPARE(m_wallet->password(QStringLiteral("yubikey_") + KEY_ID), QString());
    }

    /// The daemon can know a key since a time when it could not read its details
    void testTellsClientsWhatIsNewAboutKey()
    {
        const QString path = pathOf(KEY_ID, 0);
        storeKey(KEY_ID, "YubiKey 5 NFC", 0x010009FF, 0);
        QCOMPARE(propertyOf(path, "Name").toString(), "YubiKey 5 NFC");
        QVERIFY(QDBusConnection("client").connect({}, path, PROPERTIES, "PropertiesChanged", this,
                                                  SIGNAL(propertiesChanged(QString,QVariantMap,QStringList))));
        QSignalSpy changes(this, &TestKeyModels::propertiesChanged);

        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});
        VirtualPcsc::plugIn(READER, key);

        const QVariantMap expected{{"Name", "YubiKey 5C NFC - 12345678"}, {"DeviceModel", "YubiKey 5C NFC"},
                                   {"DeviceModelCode", 0x01000AFFU}, {"SerialNumber", SERIAL_NUMBER},
                                   {"FirmwareVersion", "5.4.3"}, {"FormFactor", "USB-C Keychain"}};
        const auto news = [&changes] {
            QVariantMap all;
            for (const QList<QVariant> &change : std::as_const(changes)) {
                all.insert(change.at(1).toMap());
            }
            return all;
        };
        for (const auto &[property, value] : expected.asKeyValueRange()) {
            QTRY_COMPARE(news().value(property), value);
            QCOMPARE(propertyOf(path, property), value);
        }
    }

Q_SIGNALS:
    void propertiesChanged(const QString &interface, const QVariantMap &values, const QStringList &unknown);

private:
    /// Starts the daemon with a key that it knows from before
    void storeKey(const QString &id, const QString &name, quint32 modelCode, quint32 serialNumber)
    {
        stopDaemon();
        OathDatabase database;
        QVERIFY(database.initialize());
        QVERIFY(database.addDevice(id, name, false));
        QVERIFY(database.updateDeviceInfo(id, Version(5, 1, 2), modelCode, serialNumber, 0));
        startDaemon();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(pathOf(id, serialNumber)));
    }

    static QString pathOf(const QString &id, quint32 serialNumber)
    {
        return QStringLiteral("/pl/jkolo/yubikey/oath/devices/")
            + (serialNumber != 0 ? QString::number(serialNumber) : QStringLiteral("dev_") + id);
    }

    static QVariant propertyOf(const QString &path, const QString &name) { return property(DEVICE, name, path); }
};

QTEST_MAIN(TestKeyModels)
#include "test_key_models.moc"
