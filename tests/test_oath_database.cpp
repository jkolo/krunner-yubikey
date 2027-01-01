/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "daemon/storage/oath_database.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTest>

#include <functional>
#include <memory>

#include "shared/types/oath_credential.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString KEY_ID = QStringLiteral("1234567890abcdef");
const QString OTHER_ID = QStringLiteral("fedcba0987654321");

QString databaseFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/krunner-yubikey/devices.db";
}

OathDatabase::DeviceRecord key(const QString &id, const QString &name = QStringLiteral("My key"))
{
    return {.deviceId = id, .deviceName = name, .lastSeen = QDateTime(QDate(2026, 12, 24), QTime(18, 30))};
}

OathCredential account(const QString &name)
{
    return {.originalName = name};
}

QStringList namesOf(const QList<OathCredential> &accounts)
{
    QStringList names;
    for (const OathCredential &account : accounts) {
        names << account.originalName;
    }
    return names;
}

} // namespace

class TestOathDatabase : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init() { open(); }

    void cleanup()
    {
        m_database.reset();
        QVERIFY(QDir(QFileInfo(databaseFile()).path()).removeRecursively());
    }

    void testRemembersKeys()
    {
        const OathDatabase::DeviceRecord stored{
            .deviceId = KEY_ID,
            .deviceName = "Klucz do pracy",
            .requiresPassword = true,
            .lastSeen = QDateTime(QDate(2026, 12, 24), QTime(18, 30)),
            .firmwareVersion = Version(5, 4, 3),
            .deviceModel = 0x83000000,
            .serialNumber = 4'000'000'000,
            .formFactor = 3,
        };
        QVERIFY(m_database->save(stored));

        open();

        const std::optional<OathDatabase::DeviceRecord> known = m_database->device(KEY_ID);
        QVERIFY(known);
        QCOMPARE(known->deviceId, KEY_ID);
        QCOMPARE(known->deviceName, stored.deviceName);
        QCOMPARE(known->requiresPassword, true);
        QCOMPARE(known->lastSeen, stored.lastSeen);
        QCOMPARE(known->firmwareVersion, stored.firmwareVersion);
        QCOMPARE(known->deviceModel, stored.deviceModel);
        QCOMPARE(known->serialNumber, stored.serialNumber);
        QCOMPARE(known->formFactor, stored.formFactor);
        QVERIFY(!m_database->device(OTHER_ID));
    }

    /// DeviceRegistry relies on the order to find out which of two records is the newer one
    void testKeepsPlaceAndAccountsOfChangedKey()
    {
        QVERIFY(m_database->save(key(OTHER_ID)));
        QVERIFY(m_database->saveCredentials(OTHER_ID, {account("GitHub:user")}));
        QVERIFY(m_database->save(key(KEY_ID)));

        QVERIFY(m_database->save(key(OTHER_ID, "New name")));

        const QList<OathDatabase::DeviceRecord> keys = m_database->devices();
        QCOMPARE(keys.size(), 2);
        QCOMPARE(keys.at(0).deviceId, OTHER_ID);
        QCOMPARE(keys.at(0).deviceName, "New name");
        QCOMPARE(keys.at(1).deviceId, KEY_ID);
        QCOMPARE(namesOf(m_database->credentials(OTHER_ID)), QStringList("GitHub:user"));
    }

    void testRemembersWhetherKeyRequiresPassword()
    {
        QVERIFY(m_database->save(key(KEY_ID)));

        QVERIFY(m_database->setRequiresPassword(KEY_ID, true));
        QVERIFY(m_database->setRequiresPassword(OTHER_ID, true));

        QCOMPARE(m_database->device(KEY_ID)->requiresPassword, true);
        QVERIFY(!m_database->device(OTHER_ID));
    }

    void testRemembersAccounts()
    {
        QVERIFY(m_database->save(key(KEY_ID)));
        const QList<OathCredential> stored{
            {.originalName = "60/Bank:user", .issuer = "Bank", .account = "user", .requiresTouch = true, .digits = 8, .period = 60,
             .algorithm = OathAlgorithm::SHA256},
            {.originalName = "counter", .account = "counter", .isTotp = false, .type = OathType::HOTP},
        };
        QVERIFY(m_database->saveCredentials(KEY_ID, stored));

        open();

        const QList<OathCredential> known = m_database->credentials(KEY_ID);
        QCOMPARE(known.size(), stored.size());
        for (qsizetype i = 0; i < known.size(); ++i) {
            QCOMPARE(known.at(i).originalName, stored.at(i).originalName);
            QCOMPARE(known.at(i).issuer, stored.at(i).issuer);
            QCOMPARE(known.at(i).account, stored.at(i).account);
            QCOMPARE(known.at(i).requiresTouch, stored.at(i).requiresTouch);
            QCOMPARE(known.at(i).isTotp, stored.at(i).isTotp);
            QCOMPARE(known.at(i).deviceId, KEY_ID);
            QCOMPARE(known.at(i).digits, stored.at(i).digits);
            QCOMPARE(known.at(i).period, stored.at(i).period);
            QCOMPARE(known.at(i).algorithm, stored.at(i).algorithm);
            QCOMPARE(known.at(i).type, stored.at(i).type);
        }
    }

    void testReplacesAccounts()
    {
        QVERIFY(m_database->save(key(KEY_ID)));
        QVERIFY(m_database->saveCredentials(KEY_ID, {account("old"), account("both")}));

        QVERIFY(m_database->saveCredentials(KEY_ID, {account("both"), account("new")}));

        QCOMPARE(namesOf(m_database->credentials(KEY_ID)), QStringList({"both", "new"}));
    }

    void testKeepsOldAccountsIfNewOnesCannotBeStored()
    {
        QVERIFY(m_database->save(key(KEY_ID)));
        QVERIFY(m_database->saveCredentials(KEY_ID, {account("old")}));

        QVERIFY(!m_database->saveCredentials(KEY_ID, {account("new"), account("new")}));

        QCOMPARE(namesOf(m_database->credentials(KEY_ID)), QStringList("old"));
        QVERIFY(m_database->saveCredentials(KEY_ID, {account("new")}));  // No transaction is left open
    }

    void testStoresNoAccountsOfUnknownKey()
    {
        QVERIFY(!m_database->saveCredentials(KEY_ID, {account("GitHub:user")}));
        QCOMPARE(m_database->credentials(KEY_ID).size(), 0);
    }

    void testRemovesKeyWithItsAccounts()
    {
        QVERIFY(m_database->save(key(KEY_ID)));
        QVERIFY(m_database->saveCredentials(KEY_ID, {account("GitHub:user")}));
        QVERIFY(m_database->save(key(OTHER_ID)));
        QVERIFY(m_database->saveCredentials(OTHER_ID, {account("Bank:user")}));

        QVERIFY(m_database->removeDevice(KEY_ID));

        QVERIFY(!m_database->device(KEY_ID));
        QCOMPARE(m_database->credentials(KEY_ID).size(), 0);
        QCOMPARE(namesOf(m_database->credentials(OTHER_ID)), QStringList("Bank:user"));
    }

    void testRemovesAllAccounts()
    {
        for (const QString &id : {KEY_ID, OTHER_ID}) {
            QVERIFY(m_database->save(key(id)));
            QVERIFY(m_database->saveCredentials(id, {account("GitHub:user")}));
        }

        QVERIFY(m_database->removeCredentials());

        QCOMPARE(m_database->credentials(KEY_ID).size(), 0);
        QCOMPARE(m_database->credentials(OTHER_ID).size(), 0);
        QCOMPARE(m_database->devices().size(), 2);
    }

    void testReadsFileOfVersion260()
    {
        useFileOfVersion260();

        open();

        const QList<OathDatabase::DeviceRecord> keys = m_database->devices();
        QCOMPARE(keys.size(), 2);
        QCOMPARE(keys.at(0).deviceId, OTHER_ID);
        QCOMPARE(keys.at(0).deviceName, "My key");
        QCOMPARE(keys.at(0).requiresPassword, false);
        QVERIFY(keys.at(0).lastSeen.isValid());
        QCOMPARE(keys.at(0).firmwareVersion, Version(5, 4, 3));
        QCOMPARE(keys.at(0).deviceModel, 0x010009FF);
        QCOMPARE(keys.at(1).deviceId, KEY_ID);
        QCOMPARE(keys.at(1).requiresPassword, true);
        const QList<OathCredential> accounts = m_database->credentials(OTHER_ID);
        QCOMPARE(namesOf(accounts), QStringList({"GitHub:user", "60/Bank:user", "counter"}));
        QCOMPARE(accounts.at(1).period, 60);
        QCOMPARE(accounts.at(1).requiresTouch, true);
        QCOMPARE(accounts.at(2).type, OathType::HOTP);
        QCOMPARE(accounts.at(2).isTotp, false);
    }

    /// Or else that version could not use the file any more when the user goes back to it
    void testHasTablesOfVersion260()
    {
        const QStringList tables = query("SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL ORDER BY name");

        useFileOfVersion260();

        QCOMPARE(tables, query("SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL ORDER BY name"));
    }

    void testAddsColumnsToFileOfEarlyVersion()
    {
        m_database.reset();
        QVERIFY(QFile::remove(databaseFile()));
        query("CREATE TABLE devices (device_id TEXT PRIMARY KEY, device_name TEXT NOT NULL, "
              "requires_password INTEGER NOT NULL DEFAULT 0, last_seen TEXT, created_at TEXT NOT NULL)");
        query("INSERT INTO devices VALUES ('1234567890abcdef', 'My key', 1, NULL, '2024-02-29T12:00:00')");

        open();

        std::optional<OathDatabase::DeviceRecord> known = m_database->device(KEY_ID);
        QVERIFY(known);
        QCOMPARE(known->deviceName, "My key");
        QCOMPARE(known->requiresPassword, true);
        QCOMPARE(known->lastSeen, QDateTime(QDate(2024, 2, 29), QTime(12, 0)));
        QVERIFY(!known->firmwareVersion.isValid());
        known->serialNumber = 12345678;
        QVERIFY(m_database->save(*known));
        QCOMPARE(m_database->device(KEY_ID)->serialNumber, 12345678);
    }

    void testKnowsNothingWithoutFile()
    {
        m_database.reset();
        QVERIFY(QFile::remove(databaseFile()));
        QVERIFY(QDir().mkdir(databaseFile()));

        open();

        QVERIFY(!m_database->isOpen());
        QVERIFY(!m_database->save(key(KEY_ID)));
        QVERIFY(!m_database->saveCredentials(KEY_ID, {account("GitHub:user")}));
        QVERIFY(!m_database->device(KEY_ID));
        QCOMPARE(m_database->devices().size(), 0);
        QCOMPARE(m_database->credentials(KEY_ID).size(), 0);
    }

    void testCanBeOpenedTwice()
    {
        auto other = std::make_unique<OathDatabase>();
        QVERIFY(other->save(key(KEY_ID)));
        QVERIFY(m_database->device(KEY_ID));

        other.reset();

        QVERIFY(m_database->save(key(OTHER_ID)));
    }

private:
    void open()
    {
        m_database.reset();
        m_database = std::make_unique<OathDatabase>();
    }

    /// Instead of the one that is there
    void useFileOfVersion260()
    {
        m_database.reset();
        QVERIFY(QFile::remove(databaseFile()));
        QFile fixture(QFINDTESTDATA("fixtures/devices-2.6.0.sql"));
        QVERIFY2(fixture.open(QIODevice::ReadOnly), qPrintable(fixture.errorString()));
        const QStringList lines = QString::fromUtf8(fixture.readAll()).split('\n', Qt::SkipEmptyParts);
        for (const QString &line : lines) {
            if (!line.startsWith("--")) {
                query(line);
            }
        }
    }

    /// Like another program
    /// @return The first column of all rows
    static QStringList query(const QString &statement)
    {
        const QString connection = QStringLiteral("test");
        const auto close = qScopeGuard([&connection] { QSqlDatabase::removeDatabase(connection); });
        QSqlDatabase database = QSqlDatabase::addDatabase("QSQLITE", connection);
        database.setDatabaseName(databaseFile());
        if (!database.open()) {
            qFatal("%s", qPrintable(database.lastError().text()));
        }
        QSqlQuery query(database);
        if (!query.exec(statement)) {
            qFatal("%s: %s", qPrintable(statement), qPrintable(query.lastError().text()));
        }
        QStringList values;
        while (query.next()) {
            values << query.value(0).toString();
        }
        return values;
    }

    std::unique_ptr<OathDatabase> m_database;
};

QTEST_GUILESS_MAIN(TestOathDatabase)
#include "test_oath_database.moc"
