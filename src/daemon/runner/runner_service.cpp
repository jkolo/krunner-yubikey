/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "runner_service.h"

#include "actions/action_controller.h"
#include "actions/notifier.h"
#include "krunner1adaptor.h"
#include "logging_categories.h"
#include "oath_settings.h"
#include "runner_search.h"
#include "ui/error_text.h"
#include "ui/key_dialogs.h"

#include <KLocalizedString>

#include <QDBusMetaType>

#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

QDBusArgument &operator<<(QDBusArgument &argument, const RunnerButton &button)
{
    argument.beginStructure();
    argument << button.id << button.text << button.iconName;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, RunnerButton &button)
{
    argument.beginStructure();
    argument >> button.id >> button.text >> button.iconName;
    argument.endStructure();
    return argument;
}

QDBusArgument &operator<<(QDBusArgument &argument, const RunnerMatch &match)
{
    argument.beginStructure();
    argument << match.id << match.text << match.iconName << match.categoryRelevance << match.relevance << match.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, RunnerMatch &match)
{
    argument.beginStructure();
    argument >> match.id >> match.text >> match.iconName >> match.categoryRelevance >> match.relevance >> match.properties;
    argument.endStructure();
    return argument;
}

RunnerService::RunnerService(const ActionTools &tools, ActionController &actions, KeyDialogs &dialogs, QDBusConnection bus)
    : m_tools(tools)
    , m_actions(actions)
    , m_dialogs(dialogs)
    , m_bus(std::move(bus))
{
    qDBusRegisterMetaType<RunnerButton>();
    qDBusRegisterMetaType<RunnerActions>();
    qDBusRegisterMetaType<RunnerMatch>();
    qDBusRegisterMetaType<RunnerMatches>();
    new Krunner1Adaptor(this);
    if (!m_bus.registerObject(PATH, this)) {
        qCCritical(OathDaemonLog) << "RunnerService: No results for KRunner:" << m_bus.lastError().message();
    }
}

RunnerService::~RunnerService()
{
    m_bus.unregisterObject(PATH);
    while (!m_searches.empty()) {
        answer(m_searches.cbegin()->first);
    }
}

RunnerActions RunnerService::Actions()
{
    return {
        {.id = RunnerAction::COPY, .text = i18n("Copy to clipboard"), .iconName = QStringLiteral("edit-copy")},
        {.id = RunnerAction::TYPE, .text = i18n("Type code"), .iconName = QStringLiteral("input-keyboard")},
        {.id = RunnerAction::DELETE, .text = i18n("Delete credential"), .iconName = QStringLiteral("edit-delete")},
    };
}

QVariantMap RunnerService::Config()
{
    return {{QStringLiteral("MinLetterCount"), MIN_QUERY_LENGTH}};
}

RunnerMatches RunnerService::Match(const QString &query)
{
    const QString client = message().service();
    answer(client);

    auto search = std::make_unique<RunnerSearch>(m_tools, query);
    if (search->isComplete()) {
        return search->matches();
    }
    setDelayedReply(true);
    connect(search.get(), &RunnerSearch::finished, this, [this, client] { answer(client); });
    m_searches.emplace(client, Waiting{.call = message(), .search = std::move(search)});
    return {};
}

void RunnerService::answer(const QString &client)
{
    const auto waiting = m_searches.extract(client);
    if (!waiting) {
        return;
    }
    m_bus.send(waiting.mapped().call.createReply(QVariant::fromValue(waiting.mapped().search->matches())));
}

void RunnerService::Run(const QString &matchId, const QString &actionId)
{
    answer(message().service());  // Or else the key would calculate codes that nobody sees any more
    const QString token = m_activation.client == message().service() ? std::exchange(m_activation, {}).token : QString();

    const std::optional<RunnerTarget> target = findTarget(matchId, knownKeys(m_tools));
    if (!target) {
        m_tools.notifier->showProblem(i18n("YubiKey OATH"), errorText({.kind = OathError::Kind::CardGone}));
        return;
    }
    switch (target->kind) {
    case RunnerTarget::Kind::Account:
        run(*target, actionId, token);
        break;
    case RunnerTarget::Kind::NewAccount:
        m_dialogs.addAccount(target->keyId, {}, token);
        break;
    case RunnerTarget::Kind::Password:
        m_dialogs.askForPassword(target->keyId, token);
        break;
    }
}

void RunnerService::run(const RunnerTarget &account, const QString &actionId, const QString &activationToken)
{
    if (actionId == RunnerAction::DELETE) {
        m_dialogs.askToDelete(account.keyId, account.accountName, activationToken);
        return;
    }
    const bool copiesByDefault = m_tools.settings->primaryAction() == OathSettings::EnumPrimaryAction::Copy;
    const bool copies = actionId == RunnerAction::COPY || (actionId != RunnerAction::TYPE && copiesByDefault);
    m_actions.start(copies ? CodeRequest::Action::Copy : CodeRequest::Action::Type, account.keyId, account.accountName);
}

void RunnerService::SetActivationToken(const QString &token)
{
    m_activation = {.client = message().service(), .token = token};
}

void RunnerService::Teardown()
{
    answer(message().service());
    if (m_activation.client == message().service()) {
        m_activation = {};
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
