/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include <memory>
#include <utility>
#include <vector>

#include "match_provider.h"

namespace YubiKeyOath {
namespace Daemon {

class CodeCalculation;
struct ActionTools;

/// @return All keys that the daemon remembers, whether they are plugged in or not
[[nodiscard]] QList<RunnerKey> knownKeys(const ActionTools &tools);

/**
 * @brief Finds results for KRunner
 *
 * Most of the time, everything is known already. But a key can be in the middle of being read, and if the user wants to
 * see codes, the key has to calculate them. KRunner can show nothing that comes later, so it has to wait for this. That
 * ends after a second, and with this object.
 */
class RunnerSearch : public QObject
{
    Q_OBJECT

public:
    /// @param tools has to outlive this object
    RunnerSearch(const ActionTools &tools, QString query);
    ~RunnerSearch() override;
    Q_DISABLE_COPY_MOVE(RunnerSearch)

    /// @return Whether there is nothing to wait for
    [[nodiscard]] bool isComplete() const;
    /// @return What is known now
    [[nodiscard]] RunnerMatches matches() const;

Q_SIGNALS:
    /// It is complete, or has taken too long. Whoever gets this may delete the search.
    void finished();

private:
    /// Finds out what there is to wait for
    void update();
    void askForCodes();

    using AccountId = std::pair<QString, QString>;  ///< ID of the key, name of the account

    const ActionTools &m_tools;
    const QString m_query;
    QHash<AccountId, QString> m_codes;  ///< Empty until the key has answered
    std::vector<std::shared_ptr<CodeCalculation>> m_calculations;
    int m_missingCodes = 0;
    bool m_waitsForKeys = false;
};

} // namespace Daemon
} // namespace YubiKeyOath
