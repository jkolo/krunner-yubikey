/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "portal_keyboard.h"

#include "portal_session.h"
#include "storage/secret_storage.h"

#include <QDBusConnection>
#include <QDBusServiceWatcher>

#include <optional>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

PortalKeyboard::PortalKeyboard(SecretStorage &secretStorage, QObject *parent)
    : QObject(parent)
    , m_secretStorage(secretStorage)
{
    // A portal that is gone does not tell that its sessions are gone, too
    const auto *const watcher = new QDBusServiceWatcher(SERVICE, QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForUnregistration, this);
    connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, [this] {
        if (m_session) {
            onEnded(Problem::Failed);
        }
    });
}

PortalKeyboard::~PortalKeyboard() = default;

void PortalKeyboard::setPersistent(bool persistent)
{
    m_persistent = persistent;
    advance();
}

void PortalKeyboard::prepare()
{
    if (m_state == State::Closed) {
        openSession();
    }
}

QFuture<PortalKeyboard::Result> PortalKeyboard::type(const QString &text)
{
    QPromise<Result> promise;
    promise.start();
    QFuture<Result> result = promise.future();
    m_texts.push_back({.text = text, .promise = std::move(promise)});
    advance();
    return result;
}

void PortalKeyboard::advance()
{
    if (m_state == State::Opening || m_state == State::Typing) {
        return;  // goes on with the next answer
    }
    forgetCanceledTexts();
    if (m_texts.empty()) {
        if (!m_persistent) {
            closeSession();
        }
    } else if (m_state == State::Closed) {
        openSession();
    } else {
        m_state = State::Typing;
        const Text &next = m_texts.front();
        m_session->type(next.text, [typing = next.promise.future()] { return !typing.isCanceled(); });
    }
}

void PortalKeyboard::forgetCanceledTexts()
{
    std::erase_if(m_texts, [](const Text &text) { return text.promise.isCanceled(); });
}

void PortalKeyboard::openSession()
{
    m_state = State::Opening;
    forgetCanceledTexts();
    if (!m_isRestoreTokenKnown) {
        const bool isForUser = !m_texts.empty();
        const auto caller = isForUser ? SecretStorage::Caller::User : SecretStorage::Caller::Daemon;
        m_secretStorage.loadRestoreToken(caller).then(this, [this, isForUser](std::optional<SecureMemory::SecureString> token) {
            m_isRestoreTokenKnown = token.has_value() || isForUser;
            m_restoreToken = std::move(token).value_or(SecureMemory::SecureString());
            if (m_isRestoreTokenKnown || !m_texts.empty()) {
                openSession();
            } else {
                m_state = State::Closed;  // The wallet can be open the next time
            }
        });
    } else if (m_restoreToken.isEmpty() && m_texts.empty()) {
        m_state = State::Closed;  // Without a token the user would be asked, but nobody has to type anything
    } else {
        startSession();
    }
}

void PortalKeyboard::startSession()
{
    m_wasIdle = false;
    m_session = std::make_unique<PortalSession>();
    connect(m_session.get(), &PortalSession::opened, this, &PortalKeyboard::onOpened);
    connect(m_session.get(), &PortalSession::typed, this, &PortalKeyboard::onTyped);
    connect(m_session.get(), &PortalSession::ended, this, &PortalKeyboard::onEnded);
    m_session->open(m_restoreToken.data());
}

void PortalKeyboard::closeSession()
{
    if (m_session) {
        m_session->disconnect(this);
        m_session.release()->deleteLater();  // it may be the one that has called us
    }
    m_state = State::Closed;
}

void PortalKeyboard::onOpened(const QString &restoreToken)
{
    if (!restoreToken.isEmpty() && restoreToken != m_restoreToken.data()) {
        m_restoreToken = SecureMemory::SecureString(restoreToken);
        m_secretStorage.saveRestoreToken(restoreToken, SecretStorage::Caller::Daemon);
    }
    m_state = State::Idle;
    advance();
    m_wasIdle = m_state == State::Idle;
}

void PortalKeyboard::onTyped()
{
    QPromise<Result> promise = std::move(m_texts.front().promise);
    m_texts.pop_front();
    m_wasIdle = true;
    m_state = State::Idle;
    advance();
    promise.addResult(Result());
    promise.finish();
}

void PortalKeyboard::onEnded(Problem problem)
{
    // It may have ended before this text without a notice. Then nothing is wrong, and a new one helps.
    const bool isStale = m_state == State::Typing && m_wasIdle && !m_session->isAnythingTyped();
    closeSession();
    if (isStale) {
        advance();
        return;
    }
    if (problem == Problem::Refused && !m_restoreToken.isEmpty()) {
        m_restoreToken = SecureMemory::SecureString();
        m_secretStorage.saveRestoreToken(QString(), SecretStorage::Caller::Daemon);  // so that prepare() does not ask again after every login
    }
    for (Text &text : std::exchange(m_texts, {})) {
        text.promise.addResult(std::unexpected(problem));
        text.promise.finish();
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
