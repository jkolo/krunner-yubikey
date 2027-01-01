/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "match_provider.h"

#include "oath_settings.h"
#include "ui/account_label.h"

#include <KLocalizedString>

#include <algorithm>
#include <array>
#include <iterator>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

// KRunner counts how often the user has chosen each ID, so they must stay as they are
QString newAccountId(const RunnerKey &key)
{
    return QStringLiteral("add-oath-to-") + key.publicId;
}

QString passwordId(const RunnerKey &key)
{
    return QStringLiteral("yubikey_password_error_") + key.id;
}

QString accountIdPrefix(const RunnerKey &key)
{
    return QStringLiteral("yubikey_%1_").arg(key.id);
}

// As in KRunner::QueryMatch::CategoryRelevance
constexpr int USUAL_CATEGORY = 50;
constexpr int HIGHEST_CATEGORY = 100;

constexpr QLatin1StringView PROGRAM_ICON("yubikey-oath");

QVariantMap properties(const QString &subtext, const QStringList &actions = {})
{
    // Without the actions, KRunner would offer all of them
    return {{QStringLiteral("subtext"), subtext}, {QStringLiteral("actions"), actions}};
}

bool isConnected(const RunnerKey &key)
{
    return key.state != DeviceState::Disconnected;
}

bool asksForNewAccount(const QString &query)
{
    const QStringList keywords{i18nc("search keyword", "add"), QStringLiteral("add"), QStringLiteral("oath"), QStringLiteral("totp"),
                               QStringLiteral("hotp")};
    return std::ranges::any_of(query.split(QLatin1Char(' '), Qt::SkipEmptyParts), [&keywords](const QString &word) {
        return keywords.contains(word, Qt::CaseInsensitive);
    });
}

double relevance(const OathCredential &account, const QString &query)
{
    if (account.originalName.startsWith(query, Qt::CaseInsensitive)) {
        return 1.0;
    }
    if (account.issuer.startsWith(query, Qt::CaseInsensitive)) {
        return 0.9;
    }
    if (account.account.startsWith(query, Qt::CaseInsensitive)) {
        return 0.8;
    }
    return 0.7;
}

QString codeAddition(const OathCredential &account)
{
    if (account.requiresTouch) {
        return QStringLiteral(" 👆");
    }
    return account.code.isEmpty() ? QString() : QStringLiteral(" - %1").arg(account.code);
}

RunnerMatch newAccountMatch(const RunnerKey &key)
{
    return {
        .id = newAccountId(key),
        .text = i18n("Add OATH to %1", key.name),
        .iconName = key.model.iconName(),
        .categoryRelevance = USUAL_CATEGORY,
        .relevance = isConnected(key) ? 1.0 : 0.8,
        .properties = properties(isConnected(key) ? i18n("Device is connected - ready to add") : i18n("Device offline - will wait for connection")),
    };
}

RunnerMatch passwordMatch(const RunnerKey &key)
{
    constexpr qsizetype SHORT = 8;
    const QString shortId = key.id.size() > SHORT ? key.id.first(SHORT) + QStringLiteral("...") : key.id;
    return {
        .id = passwordId(key),
        .text = i18n("YubiKey password required: %1", key.name),
        .iconName = PROGRAM_ICON,
        .categoryRelevance = HIGHEST_CATEGORY,
        .relevance = 1.0,
        .properties = properties(i18n("Device: %1 - Click to enter password", shortId)),
    };
}

} // namespace

bool isFoundBy(const OathCredential &account, const QString &query)
{
    return std::ranges::any_of(std::array{&account.originalName, &account.issuer, &account.account}, [&query](const QString *text) {
        return text->contains(query, Qt::CaseInsensitive);
    });
}

RunnerMatches findMatches(const QString &query, const QList<RunnerKey> &keys, const OathSettings &settings)
{
    if (query.size() < MIN_QUERY_LENGTH) {
        return {};
    }
    const bool copiesByDefault = settings.primaryAction() == OathSettings::EnumPrimaryAction::Copy;
    const QStringList actions{copiesByDefault ? RunnerAction::TYPE : RunnerAction::COPY, RunnerAction::DELETE};
    const qsizetype connectedKeys = std::ranges::count_if(keys, isConnected);

    RunnerMatches matches;
    if (asksForNewAccount(query)) {
        std::ranges::transform(keys, std::back_inserter(matches), newAccountMatch);
    }
    for (const RunnerKey &key : keys) {
        if (key.isLocked && isConnected(key) && !isDeviceStateTransitional(key.state)) {
            matches << passwordMatch(key);
        }
        for (const OathCredential &account : key.accounts) {
            if (isFoundBy(account, query)) {
                matches << RunnerMatch{
                    .id = accountIdPrefix(key) + account.originalName,
                    .text = accountLabel(account, settings.showCode() ? codeAddition(account) : QString(), key.name, connectedKeys, settings),
                    .iconName = PROGRAM_ICON,
                    .categoryRelevance = HIGHEST_CATEGORY,
                    .relevance = relevance(account, query),
                    .properties = properties(i18n("YubiKey OATH TOTP/HOTP"), actions),
                };
            }
        }
    }
    return matches;
}

std::optional<RunnerTarget> findTarget(const QString &matchId, const QList<RunnerKey> &keys)
{
    for (const RunnerKey &key : keys) {
        if (matchId == newAccountId(key)) {
            return RunnerTarget{.kind = RunnerTarget::Kind::NewAccount, .keyId = key.id};
        }
        if (matchId == passwordId(key)) {
            return RunnerTarget{.kind = RunnerTarget::Kind::Password, .keyId = key.id};
        }
        const QString prefix = accountIdPrefix(key);
        if (matchId.size() > prefix.size() && matchId.startsWith(prefix)) {
            return RunnerTarget{.kind = RunnerTarget::Kind::Account, .keyId = key.id, .accountName = matchId.sliced(prefix.size())};
        }
    }
    return std::nullopt;
}

} // namespace Daemon
} // namespace YubiKeyOath
