/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QList>
#include <QString>
#include <QVariantMap>

#include <optional>

#include "types/device_model.h"
#include "types/device_state.h"
#include "types/oath_credential.h"

namespace YubiKeyOath {
namespace Shared {
class OathSettings;
}

namespace Daemon {

/// A result as KRunner wants to have it, see org.kde.krunner1.xml
struct RunnerMatch {
    QString id;
    QString text;
    QString iconName;
    int categoryRelevance = 0;
    double relevance = 0;
    QVariantMap properties;
};
using RunnerMatches = QList<RunnerMatch>;

/// What a search has to know of a key
struct RunnerKey {
    QString id;
    QString publicId;  ///< The one that D-Bus clients see
    QString name;
    Shared::DeviceModel model;
    Shared::DeviceState state = Shared::DeviceState::Disconnected;
    bool isLocked = false;  ///< Nobody has told us the right password yet
    QList<Shared::OathCredential> accounts;  ///< A code is shown with its account, so it must still be valid
};

/// What the user has chosen
struct RunnerTarget {
    enum class Kind : quint8 {
        Account,
        NewAccount,  ///< The key is to get another one
        Password,    ///< The user is to enter it for the key
    };

    Kind kind = Kind::Account;
    QString keyId;
    QString accountName = {};  ///< As it is stored in the key

    bool operator==(const RunnerTarget &) const = default;
};

/// What the user can do with an account
namespace RunnerAction {
inline constexpr QLatin1StringView COPY("copy");
inline constexpr QLatin1StringView TYPE("type");
inline constexpr QLatin1StringView DELETE("delete");
}

/// A shorter query would find almost everything
inline constexpr int MIN_QUERY_LENGTH = 2;

/// @return Whether the user may be looking for this account
[[nodiscard]] bool isFoundBy(const Shared::OathCredential &account, const QString &query);

[[nodiscard]] RunnerMatches findMatches(const QString &query, const QList<RunnerKey> &keys, const Shared::OathSettings &settings);

/// @param matchId The ID of a result from findMatches(). The account can be gone since, and its key unplugged.
/// @return Nothing if it does not belong to any of these keys
[[nodiscard]] std::optional<RunnerTarget> findTarget(const QString &matchId, const QList<RunnerKey> &keys);

} // namespace Daemon
} // namespace YubiKeyOath
