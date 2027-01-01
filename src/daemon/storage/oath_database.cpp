/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_database.h"

#include "../logging_categories.h"

#include <QDir>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

/// Of the tables. Version 2.6.0 and older do not store any, which reads as 0.
constexpr int SCHEMA_VERSION = 1;

/// Early versions did not have them
const QStringList ADDED_COLUMNS{
    QStringLiteral("firmware_version TEXT"),
    QStringLiteral("device_model INTEGER"),
    QStringLiteral("serial_number INTEGER"),
    QStringLiteral("form_factor INTEGER"),
};

const QString SELECT_DEVICES = QStringLiteral(
    "SELECT device_id, device_name, requires_password, COALESCE(NULLIF(last_seen, ''), created_at), "
    "firmware_version, device_model, serial_number, form_factor FROM devices ");

OathDatabase::DeviceRecord deviceFrom(const QSqlQuery &row)
{
    return {
        .deviceId = row.value(0).toString(),
        .deviceName = row.value(1).toString(),
        .requiresPassword = row.value(2).toBool(),
        .lastSeen = QDateTime::fromString(row.value(3).toString(), Qt::ISODate),
        .firmwareVersion = Version::fromString(row.value(4).toString()),
        .deviceModel = row.value(5).toUInt(),
        .serialNumber = row.value(6).toUInt(),
        .formFactor = static_cast<quint8>(row.value(7).toUInt()),
    };
}

} // namespace

OathDatabase::OathDatabase()
    : m_db(QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("devices_") + QUuid::createUuid().toString(QUuid::WithoutBraces)))
{
    const QDir directory(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/krunner-yubikey"));
    m_db.setDatabaseName(directory.filePath(QStringLiteral("devices.db")));
    if (!directory.mkpath(QStringLiteral(".")) || !m_db.open()) {
        qCCritical(OathDatabaseLog) << "Could not open" << m_db.databaseName() << "-" << m_db.lastError().text();
        return;
    }
    // Without this, the accounts of a removed key would stay
    if (!run(QStringLiteral("PRAGMA foreign_keys = ON")).isActive() || !prepareTables()) {
        qCCritical(OathDatabaseLog) << "Could not prepare" << m_db.databaseName();
    }
}

OathDatabase::~OathDatabase()
{
    const QString connection = m_db.connectionName();
    m_db = QSqlDatabase();  // or else Qt would warn that the connection is still in use
    QSqlDatabase::removeDatabase(connection);
}

QSqlQuery OathDatabase::run(const QString &statement, const QVariantList &values) const
{
    QSqlQuery query(m_db);
    if (!isOpen()) {
        return query;  // The log tells it already
    }
    query.prepare(statement);
    for (const QVariant &value : values) {
        query.addBindValue(value);
    }
    if (!query.exec()) {
        qCWarning(OathDatabaseLog) << "Could not execute" << statement << "-" << query.lastError().text();
    }
    return query;
}

bool OathDatabase::prepareTables()
{
    if (QSqlQuery version = run(QStringLiteral("PRAGMA user_version")); version.next() && version.value(0).toInt() >= SCHEMA_VERSION) {
        return true;
    }

    const bool hasTables = run(QStringLiteral("CREATE TABLE IF NOT EXISTS devices ("
                                              "device_id TEXT PRIMARY KEY, "
                                              "device_name TEXT NOT NULL, "
                                              "requires_password INTEGER NOT NULL DEFAULT 0, "
                                              "last_seen TEXT, "
                                              "created_at TEXT NOT NULL, "
                                              "firmware_version TEXT, "
                                              "device_model INTEGER, "
                                              "serial_number INTEGER, "
                                              "form_factor INTEGER)")).isActive()
        && run(QStringLiteral("CREATE TABLE IF NOT EXISTS credentials ("
                              "id INTEGER PRIMARY KEY AUTOINCREMENT, "
                              "device_id TEXT NOT NULL, "
                              "credential_name TEXT NOT NULL, "
                              "issuer TEXT, "
                              "account TEXT, "
                              "period INTEGER DEFAULT 30, "
                              "algorithm INTEGER DEFAULT 1, "
                              "digits INTEGER DEFAULT 6, "
                              "type INTEGER DEFAULT 2, "
                              "requires_touch INTEGER DEFAULT 0, "
                              "FOREIGN KEY (device_id) REFERENCES devices(device_id) ON DELETE CASCADE, "
                              "UNIQUE(device_id, credential_name))")).isActive();
    if (!hasTables) {
        return false;
    }

    const QSqlRecord columns = m_db.record(QStringLiteral("devices"));
    for (const QString &column : ADDED_COLUMNS) {
        if (!columns.contains(column.section(QLatin1Char(' '), 0, 0))
            && !run(QStringLiteral("ALTER TABLE devices ADD COLUMN ") + column).isActive()) {
            return false;
        }
    }
    return run(QStringLiteral("PRAGMA user_version = %1").arg(SCHEMA_VERSION)).isActive();
}

QList<OathDatabase::DeviceRecord> OathDatabase::devices() const
{
    QList<DeviceRecord> devices;
    QSqlQuery row = run(SELECT_DEVICES + QStringLiteral("ORDER BY rowid"));
    while (row.next()) {
        devices << deviceFrom(row);
    }
    return devices;
}

std::optional<OathDatabase::DeviceRecord> OathDatabase::device(const QString &deviceId) const
{
    QSqlQuery row = run(SELECT_DEVICES + QStringLiteral("WHERE device_id = ?"), {deviceId});
    return row.next() ? std::optional(deviceFrom(row)) : std::nullopt;
}

bool OathDatabase::save(const DeviceRecord &device)
{
    const QVariantList values{
        device.deviceId,
        device.deviceName,
        device.requiresPassword ? 1 : 0,
        device.lastSeen.toString(Qt::ISODate),
        QDateTime::currentDateTime().toString(Qt::ISODate),
        device.firmwareVersion.toString(),
        device.deviceModel,
        device.serialNumber,
        static_cast<uint>(device.formFactor),
    };
    return run(QStringLiteral("INSERT INTO devices (device_id, device_name, requires_password, last_seen, created_at, "
                              "firmware_version, device_model, serial_number, form_factor) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?) "
                              "ON CONFLICT (device_id) DO UPDATE SET device_name = excluded.device_name, "
                              "requires_password = excluded.requires_password, last_seen = excluded.last_seen, "
                              "firmware_version = excluded.firmware_version, device_model = excluded.device_model, "
                              "serial_number = excluded.serial_number, form_factor = excluded.form_factor"), values).isActive();
}

bool OathDatabase::setRequiresPassword(const QString &deviceId, bool requiresPassword)
{
    return run(QStringLiteral("UPDATE devices SET requires_password = ? WHERE device_id = ?"), {requiresPassword ? 1 : 0, deviceId}).isActive();
}

bool OathDatabase::removeDevice(const QString &deviceId)
{
    return run(QStringLiteral("DELETE FROM devices WHERE device_id = ?"), {deviceId}).isActive();
}

QList<OathCredential> OathDatabase::credentials(const QString &deviceId) const
{
    QList<OathCredential> credentials;
    QSqlQuery row = run(QStringLiteral("SELECT credential_name, issuer, account, period, algorithm, digits, type, requires_touch "
                                       "FROM credentials WHERE device_id = ? ORDER BY id"), {deviceId});
    while (row.next()) {
        const auto type = static_cast<OathType>(row.value(6).toInt());
        credentials << OathCredential{
            .originalName = row.value(0).toString(),
            .issuer = row.value(1).toString(),
            .account = row.value(2).toString(),
            .code = {},
            .requiresTouch = row.value(7).toBool(),
            .isTotp = type == OathType::TOTP,
            .deviceId = deviceId,
            .digits = row.value(5).toInt(),
            .period = row.value(3).toInt(),
            .algorithm = static_cast<OathAlgorithm>(row.value(4).toInt()),
            .type = type,
        };
    }
    return credentials;
}

bool OathDatabase::saveCredentials(const QString &deviceId, const QList<OathCredential> &credentials)
{
    if (!m_db.transaction()) {
        return false;
    }
    const auto insert = [this, &deviceId](const OathCredential &credential) {
        const QVariantList values{
            deviceId,
            credential.originalName,
            credential.issuer,
            credential.account,
            credential.period,
            static_cast<int>(credential.algorithm),
            credential.digits,
            static_cast<int>(credential.type),
            credential.requiresTouch ? 1 : 0,
        };
        return run(QStringLiteral("INSERT INTO credentials (device_id, credential_name, issuer, account, period, algorithm, digits, "
                                  "type, requires_touch) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"), values).isActive();
    };
    if (run(QStringLiteral("DELETE FROM credentials WHERE device_id = ?"), {deviceId}).isActive()
        && std::ranges::all_of(credentials, insert) && m_db.commit()) {
        return true;
    }
    m_db.rollback();
    return false;
}

bool OathDatabase::removeCredentials()
{
    return run(QStringLiteral("DELETE FROM credentials")).isActive();
}

} // namespace Daemon
} // namespace YubiKeyOath
