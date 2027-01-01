/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <map>
#include <memory>

#include "actions/code_request.h"
#include "match_provider.h"

namespace YubiKeyOath {
namespace Daemon {

class ActionController;
class KeyDialogs;
class RunnerSearch;

/// A button of a result. KRunner asks for all of them before its first search.
struct RunnerButton {
    QString id;
    QString text;
    QString iconName;
};
using RunnerActions = QList<RunnerButton>;

QDBusArgument &operator<<(QDBusArgument &argument, const RunnerButton &button);
const QDBusArgument &operator>>(const QDBusArgument &argument, RunnerButton &button);
QDBusArgument &operator<<(QDBusArgument &argument, const RunnerMatch &match);
const QDBusArgument &operator>>(const QDBusArgument &argument, RunnerMatch &match);

/**
 * @brief Gives KRunner its results, and does what the user chooses there
 *
 * KRunner calls this object over D-Bus (org.kde.krunner1.xml), so that nothing of this program runs in its process.
 */
class RunnerService : public QObject, protected QDBusContext
{
    Q_OBJECT

public:
    static inline const QString PATH = QStringLiteral("/pl/jkolo/yubikey/oath/runner");

    /// @param tools, @p actions and @p dialogs have to outlive this object
    RunnerService(const ActionTools &tools, ActionController &actions, KeyDialogs &dialogs, QDBusConnection bus);
    ~RunnerService() override;
    Q_DISABLE_COPY_MOVE(RunnerService)

public Q_SLOTS:
    // NOLINTBEGIN(readability-identifier-naming) - KRunner calls them by these names
    RunnerActions Actions();
    QVariantMap Config();
    RunnerMatches Match(const QString &query);
    /// @param actionId Empty for what the user has set as the primary action
    void Run(const QString &matchId, const QString &actionId);
    /// Comes right before Run(). With it, a window of ours may take the focus from KRunner.
    void SetActivationToken(const QString &token);
    /// The user has closed KRunner
    void Teardown();
    // NOLINTEND(readability-identifier-naming)

private:
    /// Ends the search of a program, if it is still waiting for one
    void answer(const QString &client);
    void run(const RunnerTarget &account, const QString &actionId, const QString &activationToken);

    struct Waiting {
        QDBusMessage call;
        std::unique_ptr<RunnerSearch> search;
    };

    const ActionTools m_tools;
    ActionController &m_actions;
    KeyDialogs &m_dialogs;
    QDBusConnection m_bus;
    struct {
        QString client;  ///< The program that has sent it. Somebody else has not got the click of the user.
        QString token;
    } m_activation;  ///< For the next Run()
    std::map<QString, Waiting> m_searches;  ///< By the name of the program on the bus. Each one only needs the last.
};

} // namespace Daemon
} // namespace YubiKeyOath
