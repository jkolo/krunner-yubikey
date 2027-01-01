/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDateTime>
#include <QList>
#include <QSqlDatabase>
#include <QString>
#include <QVariantList>

#include <optional>

#include "shared/types/oath_credential.h"
#include "shared/utils/version.h"

class QSqlQuery;

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Remembers the keys and, if the user wants that, their accounts
 *
 * They are in ~/.local/share/krunner-yubikey/devices.db. Version 2.6.0 has to be able to read and to write that file as well,
 * because the user may go back to it.
 *
 * Use it only in the thread that has created it: Qt does not allow others to use the connection. If the file cannot be used,
 * nothing is known and nothing can be stored.
 */
class OathDatabase
{
public:
    struct DeviceRecord {
        QString deviceId;
        QString deviceName;
        bool requiresPassword = false;
        QDateTime lastSeen;
        Shared::Version firmwareVersion;
        quint32 deviceModel = 0;   ///< DeviceModel::code() of the program version that has stored it
        quint32 serialNumber = 0;  ///< 0 if the key does not tell any
        quint8 formFactor = 0;     ///< 0 if the key does not tell any
    };

    OathDatabase();
    ~OathDatabase();
    Q_DISABLE_COPY_MOVE(OathDatabase)

    [[nodiscard]] bool isOpen() const { return m_db.isOpen(); }

    /// @return All known keys, in the order in which they were added
    [[nodiscard]] QList<DeviceRecord> devices() const;
    [[nodiscard]] std::optional<DeviceRecord> device(const QString &deviceId) const;
    /// Adds the key, or replaces what is known of it. This does not change its place among the others.
    bool save(const DeviceRecord &device);
    /// Does nothing if the key is not known
    bool setRequiresPassword(const QString &deviceId, bool requiresPassword);
    /// With its accounts
    bool removeDevice(const QString &deviceId);

    [[nodiscard]] QList<Shared::OathCredential> credentials(const QString &deviceId) const;
    /// Replaces all accounts of a known key. If that fails, the old ones stay.
    bool saveCredentials(const QString &deviceId, const QList<Shared::OathCredential> &credentials);
    /// Of all keys
    bool removeCredentials();

private:
    bool prepareTables();
    /// @return An active query, or an inactive one if it has failed. Then the log tells why.
    QSqlQuery run(const QString &statement, const QVariantList &values = {}) const;

    QSqlDatabase m_db;
};

} // namespace Daemon
} // namespace YubiKeyOath
