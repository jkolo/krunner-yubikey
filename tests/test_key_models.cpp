/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDBusConnection>
#include <QDBusPendingCall>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDateTime>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTest>

#include <memory>

#include <winscard.h>

#include "daemon/oath/oath_device.h"
#include "daemon/oath/oath_device_manager.h"
#include "daemon/services/device_registry.h"
#include "daemon/storage/oath_database.h"
#include "helpers/daemon_test.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"
#include "shared/types/device_model.h"
#include "shared/types/device_state.h"
#include "shared/types/managed_objects.h"
#include "shared/utils/version.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

using Key = std::shared_ptr<VirtualOathDevice>;

const QString OTHER_READER = QStringLiteral("Some NFC reader 00 00");

constexpr quint32 SERIAL_NUMBER = 12345678;
constexpr quint32 NITROKEY_SERIAL_NUMBER = 0x218A715F;
constexpr quint32 NITROKEY_3 = 0x83000000;
/// Before firmware 1.5, a Nitrokey does not tell which one it is
const QString OLD_NITROKEY_ID = QStringLiteral("4e6974726f6b6579");
const QString OTHER_ID = QStringLiteral("fedcba0987654321");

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
        for (const auto &[application, number] : {std::pair(Version(4, 10, 0), 0U), std::pair(Version(4, 13, 0), NITROKEY_SERIAL_NUMBER)}) {
            const QByteArray version = application.toString().toLatin1();
            for (const QString &reader : {NITROKEY_READER, OTHER_READER}) {
                const auto withPin = std::make_shared<VirtualNitrokey>(KEY_ID, application);
                withPin->setPin();
                QTest::addRow("Nitrokey with version %s and a PIN%s", version.constData(), reader == OTHER_READER ? ", on a reader" : "")
                    << Key(withPin) << reader << "Nitrokey 3" << NITROKEY_3 << number;
            }
        }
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
        QCOMPARE(propertyOf(path, "SupportsPassword"), propertyOf(path, "DeviceModel") != "Nitrokey 3");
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

    void testNamesKey_data()
    {
        QTest::addColumn<QString>("storedName");
        QTest::addColumn<quint32>("storedCode");
        QTest::addColumn<quint32>("storedSerialNumber");
        QTest::addColumn<QString>("name");
        const quint32 guessed = DeviceModel::yubiKey(Version(5, 4, 3), 0, false).code();
        const quint32 yubiKey4 = DeviceModel::yubiKey(Version(4, 3, 5), 0, false).code();
        const QString complete = QStringLiteral("YubiKey 5C NFC - 12345678");

        // Names that the daemon has chosen when it knew less about the key
        QTest::newRow("only the ID") << "YubiKey (...90abcdef)" << 0U << 0U << complete;
        QTest::newRow("whole ID (version 1.0)") << "YubiKey 1234567890abcdef" << 0U << 0U << complete;
        QTest::newRow("guessed model") << "YubiKey 5 NFC" << guessed << 0U << complete;
        QTest::newRow("second of the guessed model") << "YubiKey 5 NFC 2" << guessed << 0U << complete;
        QTest::newRow("no serial number") << "YubiKey 5C NFC" << 0x01000AFFU << 0U << complete;
        QTest::newRow("wrong model") << "YubiKey 4 - 12345678" << yubiKey4 << SERIAL_NUMBER << complete;
        QTest::newRow("guessed Nitrokey") << "Nitrokey 3A NFC - 12345678" << 0x0100090FU << SERIAL_NUMBER << complete;
        QTest::newRow("5Ci (version 2.6.0)") << "YubiKey 5C - 12345678" << 0x010006FFU << SERIAL_NUMBER << complete;
        QTest::newRow("NEO (version 2.6.0)") << "Unknown YubiKey" << 0U << 0U << complete;

        for (const char *own : {"Work", "YubiKey 5 NFC spare", "YubiKey 5 NFC"}) {
            QTest::addRow("own name: %s", own) << own << guessed << SERIAL_NUMBER << own;
        }
    }

    void testNamesKey()
    {
        QFETCH(const QString, storedName);
        QFETCH(const quint32, storedCode);
        QFETCH(const quint32, storedSerialNumber);
        storeKey(KEY_ID, storedName, storedCode, storedSerialNumber);
        const QString path = pathOf(KEY_ID, storedSerialNumber);
        QCOMPARE(propertyOf(path, "Name").toString(), storedName);
        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});

        VirtualPcsc::plugIn(READER, key);

        QTRY_COMPARE(state(path), DeviceState::Ready);
        QTEST(propertyOf(path, "Name").toString(), "name");
    }

    /// Only these need a number to tell them apart
    void testNamesKeysWithoutSerialNumber()
    {
        storeKey("0000000000000001", "YubiKey 5 NFC - 1", 0x010009FF, 0);
        const auto nameAfterConnecting = [this](const QString &id) {
            VirtualPcsc::plugIn(READER, std::make_shared<VirtualYubiKey>(id));
            const bool isReady = QTest::qWaitFor([&] { return state(pathOf(id, 0)) == DeviceState::Ready; });
            const QString name = propertyOf(pathOf(id, 0), "Name").toString();
            VirtualPcsc::unplug(READER);
            return isReady && QTest::qWaitFor([&] { return !tools().devices->getDevice(id); }) ? name : QString();
        };

        for (int i = 0; i < 2; ++i) {
            QCOMPARE(nameAfterConnecting(KEY_ID), "YubiKey 5 NFC");
            QCOMPARE(nameAfterConnecting(OTHER_ID), "YubiKey 5 NFC 2");
        }
    }

    void testChangesName_data()
    {
        QTest::addColumn<QString>("entered");
        QTest::addColumn<QString>("name");
        const QString longest(64, QLatin1Char('a'));
        QTest::newRow("own name") << "Work" << "Work";
        QTest::newRow("spaces around it") << " Work  " << "Work";
        QTest::newRow("longest") << longest << longest;
        QTest::newRow("too long") << longest + QLatin1Char('a') << "Old";
        QTest::newRow("empty") << "" << "Old";
        QTest::newRow("only spaces") << "   " << "Old";
    }

    void testChangesName()
    {
        QFETCH(const QString, entered);
        QFETCH(const QString, name);
        storeKey(KEY_ID, "Old", 0x010009FF, 0);
        const QString path = pathOf(KEY_ID, 0);

        const QDBusPendingCall change =
            call(path, PROPERTIES, "Set", {DEVICE, "Name", QVariant::fromValue(QDBusVariant(entered))});

        QTRY_VERIFY(change.isFinished());
        QCOMPARE(propertyOf(path, "Name").toString(), name);
        stopDaemon();
        startDaemon();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));
        QCOMPARE(propertyOf(path, "Name").toString(), name);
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
            tools().devices->readCredentials(*tools().devices->getDevice(KEY_ID));
        } else {
            VirtualPcsc::unplug(READER);
            QTRY_COMPARE(state(path), DeviceState::Disconnected);
            key->resetOath(newId);
            VirtualPcsc::plugIn(READER, key);
        }

        QTRY_COMPARE(propertyOf(path, "RequiresPassword").toBool(), false);
        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(propertyOf(path, "Name").toString(), newName);
        QVERIFY(tools().devices->getDevice(newId));
        QCOMPARE(tools().registry->devices().size(), 1);
        QTRY_COMPARE(m_wallet->password(QStringLiteral("yubikey_") + KEY_ID), QString());
    }

    void testKeepsDifferentKeysAtStart_data()
    {
        QTest::addColumn<quint32>("otherCode");
        QTest::addColumn<quint32>("serialNumber");
        QTest::newRow("two keys that do not tell their serial number") << 0x100009FEU << 0U;
        // Nobody can use both at once then, because the D-Bus path is made of it. But nothing may get lost.
        QTest::newRow("same serial number, but of another brand") << 0x83000000U << SERIAL_NUMBER;
    }

    void testKeepsDifferentKeysAtStart()
    {
        QFETCH(const quint32, otherCode);
        QFETCH(const quint32, serialNumber);
        m_wallet->setPassword("yubikey_" + OTHER_ID, "password");
        stopDaemon();
        addRecord(OTHER_ID, "Home", otherCode, serialNumber, true);
        addRecord(KEY_ID, "Work", 0x100009FE, serialNumber);

        startDaemon();

        const QList<DeviceInfo> keys = tools().registry->devices();
        QCOMPARE(keys.size(), 2);
        QCOMPARE(tools().registry->device(OTHER_ID).deviceName, "Home");
        QCOMPARE(tools().registry->device(KEY_ID).deviceName, "Work");
        QTest::qWait(200);  // The wallet has a thread of its own
        QCOMPARE(m_wallet->password("yubikey_" + OTHER_ID), "password");
    }

    void testForgetsOldIdsAtStart_data()
    {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QString>("oldId");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("oldName");
        QTest::addColumn<quint32>("oldCode");
        QTest::addColumn<QString>("newName");
        const quint32 code = 0x01000AFF;
        const QString defaultName = QStringLiteral("YubiKey 5C NFC - 12345678");
        QTest::newRow("no own name") << KEY_ID << OTHER_ID << defaultName << defaultName << code << defaultName;
        QTest::newRow("no own name, other order") << OTHER_ID << KEY_ID << defaultName << defaultName << code << defaultName;
        QTest::newRow("own name before the reset") << KEY_ID << OTHER_ID << defaultName << "Work" << code << "Work";
        QTest::newRow("own name since the reset") << KEY_ID << OTHER_ID << "Work" << defaultName << code << "Work";
        QTest::newRow("two own names") << KEY_ID << OTHER_ID << "Work" << "Home" << code << "Work";
        // Version 2.6.0 could know the serial number, but not the model
        QTest::newRow("unknown model") << KEY_ID << OTHER_ID << defaultName << "Unknown YubiKey - 12345678" << 0U << defaultName;
    }

    /// Version 2.6.0 took a key for another one after "ykman oath reset", but gave both the same path
    void testForgetsOldIdsAtStart()
    {
        QFETCH(const QString, id);
        QFETCH(const QString, oldId);
        QFETCH(const QString, name);
        QFETCH(const QString, oldName);
        QFETCH(const quint32, oldCode);
        QFETCH(const QString, newName);
        const QString oldEntry = QStringLiteral("yubikey_") + oldId;
        m_wallet->setPassword(oldEntry, "password");
        stopDaemon();
        addRecord(oldId, oldName, oldCode, SERIAL_NUMBER, true);
        setLastSeen(oldId, "2099-01-01T12:00:00");  // The clock may have been put back since
        addRecord(id, name, 0x01000AFF, SERIAL_NUMBER);
        startDaemon();
        const QString path = pathOf(id, SERIAL_NUMBER);
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));

        const QList<DeviceInfo> keys = tools().registry->devices();
        QCOMPARE(keys.size(), 1);
        QCOMPARE(keys.first().deviceId, id);
        QCOMPARE(propertyOf(path, "Name").toString(), newName);
        QTRY_COMPARE(m_wallet->password(oldEntry), QString());

        const auto key = std::make_shared<VirtualYubiKey>(id);
        key->setManagementPages({YUBIKEY_5C_NFC});
        VirtualPcsc::plugIn(READER, key);
        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(propertyOf(path, "Name").toString(), newName);
    }

    void testKeepsLastNameAfterSeveralResets()
    {
        stopDaemon();
        addRecord("0123456789abcdef", "Home", 0x01000AFF, SERIAL_NUMBER);
        addRecord(OTHER_ID, "Work", 0x01000AFF, SERIAL_NUMBER);
        addRecord(KEY_ID, "YubiKey 5C NFC - 12345678", 0x01000AFF, SERIAL_NUMBER);
        startDaemon();
        const QString path = pathOf(KEY_ID, SERIAL_NUMBER);
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));

        QCOMPARE(tools().registry->devices().size(), 1);
        QCOMPARE(propertyOf(path, "Name").toString(), "Work");
    }

    /// Forgetting a key deletes its password, too
    void testKeepsOtherKeys_data()
    {
        QTest::addColumn<quint32>("serialNumber");
        QTest::addColumn<quint32>("otherCode");
        QTest::addColumn<quint32>("otherSerialNumber");
        QTest::newRow("other serial number") << SERIAL_NUMBER << 0x01000AFFU << SERIAL_NUMBER + 1;
        QTest::newRow("unknown serial number") << SERIAL_NUMBER << 0x01000AFFU << 0U;
        QTest::newRow("two unknown serial numbers") << 0U << 0x01000AFFU << 0U;
        QTest::newRow("other brand") << SERIAL_NUMBER << 0x83000000U << SERIAL_NUMBER;
    }

    void testKeepsOtherKeys()
    {
        QFETCH(const quint32, serialNumber);
        QFETCH(const quint32, otherCode);
        QFETCH(const quint32, otherSerialNumber);
        const QString otherEntry = QStringLiteral("yubikey_") + OTHER_ID;
        m_wallet->setPassword(otherEntry, "password");
        stopDaemon();
        addRecord(OTHER_ID, "Home", otherCode, otherSerialNumber, true);
        addRecord(KEY_ID, "Work", 0x01000AFF, serialNumber);
        startDaemon();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(pathOf(OTHER_ID, otherSerialNumber)));
        QCOMPARE(tools().registry->devices().size(), 2);

        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        if (serialNumber != 0) {
            key->setManagementPages({YUBIKEY_5C_NFC});
        }
        VirtualPcsc::plugIn(READER, key);

        QTRY_VERIFY(tools().devices->getDevice(KEY_ID) && tools().devices->getDevice(KEY_ID)->state() == DeviceState::Ready);
        QCOMPARE(tools().registry->devices().size(), 2);
        QCOMPARE(m_wallet->password(otherEntry), "password");
        QVERIFY(QDBusConnection::sessionBus().objectRegisteredAt(pathOf(OTHER_ID, otherSerialNumber)));
    }

    /// It gets connected to through the second reader with its new ID, while the daemon knows it by the old one in the first
    void testFollowsKeyInTwoReadersAfterReset()
    {
        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});
        VirtualPcsc::plugIn(READER, key);
        const QString path = pathOf(KEY_ID, SERIAL_NUMBER);
        QTRY_COMPARE(state(path), DeviceState::Ready);
        key->resetOath(OTHER_ID);
        VirtualPcsc::placeCard(OTHER_READER, key);
        QTRY_VERIFY(tools().devices->getDevice(OTHER_ID));
        QTest::qWait(300);

        VirtualPcsc::takeCard(OTHER_READER);

        QTRY_VERIFY(tools().devices->getDevice(OTHER_ID) && tools().devices->getDevice(OTHER_ID)->readerName() == READER);
        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(tools().registry->devices().size(), 1);
    }

    /// The daemon could not know that it was the same key while an answer was missing
    void testForgetsOldIdWhenSerialNumberIsKnown()
    {
        stopDaemon();
        addRecord(OTHER_ID, "Work", 0x01000AFF, SERIAL_NUMBER);
        addRecord(KEY_ID, "YubiKey 5 NFC", 0x010009FF, 0);
        startDaemon();
        const QString path = pathOf(KEY_ID, 0);
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));
        QCOMPARE(tools().registry->devices().size(), 2);

        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});
        VirtualPcsc::plugIn(READER, key);

        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(tools().registry->devices().size(), 1);
        QCOMPARE(propertyOf(path, "Name").toString(), "Work");
        QVERIFY(!QDBusConnection::sessionBus().objectRegisteredAt(pathOf(OTHER_ID, SERIAL_NUMBER)));
    }

    /// The daemon can know a key since a time when it could not read its details
    void testTellsClientsWhatIsNewAboutKey()
    {
        const QString path = pathOf(KEY_ID, 0);
        storeKey(KEY_ID, "YubiKey 5 NFC", 0x010009FF, 0);
        QCOMPARE(propertyOf(path, "Name").toString(), "YubiKey 5 NFC");
        const QSignalSpy changes = watchProperties(path);

        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});
        VirtualPcsc::plugIn(READER, key);

        const QVariantMap expected{{"Name", "YubiKey 5C NFC - 12345678"}, {"DeviceModel", "YubiKey 5C NFC"},
                                   {"DeviceModelCode", 0x01000AFFU}, {"SerialNumber", SERIAL_NUMBER},
                                   {"FirmwareVersion", "5.4.3"}, {"FormFactor", "USB-C Keychain"},
                                   {"IconName", "yubikey-5c-nfc"}};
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

    /// The settings show it for a key that is not plugged in
    void testTellsWhenKeyWasLastSeen()
    {
        const QString path = pathOf(KEY_ID, 0);
        storeKey(KEY_ID, "YubiKey 5 NFC", 0x010009FF, 0);
        stopDaemon();
        setLastSeen(KEY_ID, "2020-01-01T12:00:00");
        startDaemon();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));
        const auto lastSeen = [&path] {
            return QDateTime::fromMSecsSinceEpoch(property(DEVICE_SESSION, "LastSeen", path).toLongLong());
        };
        QCOMPARE(lastSeen().date(), QDate(2020, 1, 1));
        const QSignalSpy changes = watchProperties(path);
        const auto timesTold = [&changes] {
            return std::ranges::count_if(changes, [](const QVariantList &change) { return change.at(1).toMap().contains("LastSeen"); });
        };

        VirtualPcsc::plugIn(READER, std::make_shared<VirtualYubiKey>(KEY_ID));
        QTRY_COMPARE(state(path), DeviceState::Ready);
        QCOMPARE(timesTold(), 1);
        QTest::qWait(1000);  // The database has whole seconds
        VirtualPcsc::unplug(READER);
        QTRY_COMPARE(state(path), DeviceState::Disconnected);

        QCOMPARE(timesTold(), 2);
        QCOMPARE_LT(qAbs(lastSeen().secsTo(QDateTime::currentDateTime())), 60);
    }

    /// Clients ignore the change of a property that comes with the wrong interface
    void testTellsEachChangeOnce()
    {
        const QString path = pathOf(KEY_ID, 0);
        storeKey(KEY_ID, "YubiKey 5 NFC", 0x010009FF, 0);
        stopDaemon();
        setLastSeen(KEY_ID, "2020-01-01T12:00:00");
        startDaemon();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(path));
        QSignalSpy changes = watchProperties(path);

        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});
        key->setPassword("password");
        VirtualPcsc::plugIn(READER, key);
        const auto told = [&changes] {
            QStringList summary = summaryOf(changes);
            summary.removeAll("DeviceSession: State");  // The states can follow each other faster than the daemon tells them
            return summary;
        };
        const QStringList pluggedIn{
            "Device: DeviceModel, DeviceModelCode, FirmwareVersion, FormFactor, IconName, Name, SerialNumber",
            "DeviceSession: LastSeen",
            "Device: RequiresPassword",
            "DeviceSession: HasValidPassword",
        };
        QTRY_COMPARE(told(), pluggedIn);
        QTRY_COMPARE(state(path), DeviceState::Ready);

        changes.clear();
        for (const QString name : {"Work", " Work "}) {
            const QDBusPendingCall renamed = call(path, PROPERTIES, "Set", {DEVICE, "Name", QVariant::fromValue(QDBusVariant(name))});
            QTRY_VERIFY(renamed.isFinished());
        }
        QTRY_COMPARE(summaryOf(changes), QStringList("Device: Name"));

        changes.clear();
        QTest::qWait(1000);  // The database has whole seconds
        VirtualPcsc::unplug(READER);
        const QStringList unplugged{"DeviceSession: LastSeen", "DeviceSession: State", "DeviceSession: HasValidPassword"};
        QTRY_COMPARE(summaryOf(changes), unplugged);
        QCOMPARE(changes.at(1).at(1).toMap().value("State").typeName(), "uchar");
    }

    /// Clients ask for all keys at once, and for single properties later
    void testListsKeyWithItsProperties()
    {
        QDBusConnection("client").connect({}, "/pl/jkolo/yubikey/oath", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", this,
                                          SIGNAL(interfacesAdded(QDBusObjectPath,InterfacePropertiesMap)));
        const QSignalSpy added(this, &TestKeyModels::interfacesAdded);
        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setManagementPages({YUBIKEY_5C_NFC});
        VirtualPcsc::plugIn(READER, key);
        const QString path = pathOf(KEY_ID, SERIAL_NUMBER);
        QTRY_COMPARE(state(path), DeviceState::Ready);

        const QDBusPendingReply<ManagedObjectMap> keys =
            call("/pl/jkolo/yubikey/oath", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", {});
        QTRY_VERIFY(keys.isFinished());
        const InterfacePropertiesMap listed = keys.value().value(QDBusObjectPath(path));

        QCOMPARE(listed.keys(), QStringList({DEVICE, DEVICE_SESSION}));
        QCOMPARE(listed.value(DEVICE).size(), 11);
        QCOMPARE(listed.value(DEVICE_SESSION).size(), 4);
        QCOMPARE(added.size(), 1);
        const auto announced = added.constFirst().at(1).value<InterfacePropertiesMap>();
        QCOMPARE(announced.value(DEVICE).keys(), listed.value(DEVICE).keys());
        QCOMPARE(announced.value(DEVICE_SESSION).keys(), listed.value(DEVICE_SESSION).keys());
        QCOMPARE(announced.value(DEVICE_SESSION).value("State").typeName(), "uchar");
        for (const auto &[interface, properties] : listed.asKeyValueRange()) {
            const QDBusPendingReply<QVariantMap> single = call(path, PROPERTIES, "GetAll", {interface});
            QTRY_VERIFY(single.isFinished());
            QCOMPARE(properties, single.value());
            for (const auto &[name, value] : properties.asKeyValueRange()) {
                QCOMPARE(value.typeName(), single.value().value(name).typeName());
            }
        }
    }

Q_SIGNALS:
    void propertiesChanged(const QString &interface, const QVariantMap &values, const QStringList &unknown);
    void interfacesAdded(const QDBusObjectPath &path, const InterfacePropertiesMap &interfaces);

private:
    /// @return What the daemon tells its clients from now on
    QSignalSpy watchProperties(const QString &path)
    {
        QDBusConnection("client").connect({}, path, PROPERTIES, "PropertiesChanged", this,
                                          SIGNAL(propertiesChanged(QString,QVariantMap,QStringList)));
        return QSignalSpy(this, &TestKeyModels::propertiesChanged);
    }

    /// @return For example "Device: Name, SerialNumber" for each signal
    static QStringList summaryOf(const QSignalSpy &changes)
    {
        QStringList summary;
        for (const QVariantList &change : changes) {
            summary << change.at(0).toString().section('.', -1) + ": " + change.at(1).toMap().keys().join(", ");
        }
        return summary;
    }

    /// Starts the daemon with a key that it knows from before
    void storeKey(const QString &id, const QString &name, quint32 modelCode, quint32 serialNumber)
    {
        stopDaemon();
        addRecord(id, name, modelCode, serialNumber);
        startDaemon();
        QTRY_VERIFY(QDBusConnection::sessionBus().objectRegisteredAt(pathOf(id, serialNumber)));
    }

    /// While the daemon does not run
    static void addRecord(const QString &id, const QString &name, quint32 modelCode, quint32 serialNumber, bool requiresPassword = false)
    {
        OathDatabase database;
        QVERIFY(database.isOpen());
        QVERIFY(database.save({.deviceId = id, .deviceName = name, .requiresPassword = requiresPassword,
                               .lastSeen = QDateTime::currentDateTime(), .firmwareVersion = Version(5, 1, 2), .deviceModel = modelCode,
                               .serialNumber = serialNumber}));
    }

    static void setLastSeen(const QString &id, const QString &time)
    {
        const QString connection = QStringLiteral("test");
        const auto close = qScopeGuard([&connection] { QSqlDatabase::removeDatabase(connection); });
        QSqlDatabase database = QSqlDatabase::addDatabase("QSQLITE", connection);
        database.setDatabaseName(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/krunner-yubikey/devices.db");
        QVERIFY2(database.open(), qPrintable(database.lastError().text()));
        QSqlQuery query(database);
        query.prepare("UPDATE devices SET last_seen = ? WHERE device_id = ?");
        query.addBindValue(time);
        query.addBindValue(id);
        QVERIFY2(query.exec(), qPrintable(query.lastError().text()));
        QCOMPARE(query.numRowsAffected(), 1);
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
