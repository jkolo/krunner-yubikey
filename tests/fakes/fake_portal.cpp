/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "fake_portal.h"

#include <QDBusError>

#include <utility>

namespace {

constexpr uint SUCCESS = 0;
constexpr uint REFUSED = 1;
constexpr uint FAILED = 2;

QString pathElement(const QString &program)
{
    return program.sliced(1).replace(QLatin1Char('.'), QLatin1Char('_'));
}

} // namespace

void FakePortal::decide(User decision)
{
    const std::scoped_lock lock(m_mutex);
    if (const std::optional<Question> question = std::exchange(m_question, std::nullopt)) {
        decision == User::Permits ? start(*question) : refuse(*question);
    }
}

void FakePortal::addToken(const QString &token)
{
    const std::scoped_lock lock(m_mutex);
    m_tokens.insert(token);
}

QString FakePortal::typed() const
{
    const std::scoped_lock lock(m_mutex);
    return m_typed;
}

bool FakePortal::isAnyKeyPressed() const
{
    const std::scoped_lock lock(m_mutex);
    return !m_pressed.isEmpty();
}

int FakePortal::openSessions() const
{
    const std::scoped_lock lock(m_mutex);
    return static_cast<int>(m_sessions.size());
}

QStringList FakePortal::usedAgain() const
{
    const std::scoped_lock lock(m_mutex);
    return m_usedAgain;
}

void FakePortal::endSessions(bool tellPrograms)
{
    const std::scoped_lock lock(m_mutex);
    for (const auto &[path, session] : std::exchange(m_sessions, {}).asKeyValueRange()) {
        if (tellPrograms) {
            QDBusMessage closed = QDBusMessage::createTargetedSignal(session.program, path, QStringLiteral("org.freedesktop.portal.Session"),
                                                                     QStringLiteral("Closed"));
            closed << QVariantMap();
            QDBusConnection(SERVICE).send(closed);
        }
        QDBusConnection(SERVICE).unregisterObject(path);
    }
}

void FakePortal::clear()
{
    endSessions(false);
    const std::scoped_lock lock(m_mutex);
    user = User::Permits;
    timesAsked = 0;
    sessionsStarted = 0;
    isBroken = false;
    m_paths.clear();
    m_usedAgain.clear();
    m_tokens.clear();
    m_question.reset();
    m_typed.clear();
    m_pressed.clear();
}

QDBusObjectPath FakePortal::CreateSession(const QVariantMap &options)
{
    const std::scoped_lock lock(m_mutex);
    const QString program = message().service();
    const QString path = PATH + QStringLiteral("/session/%1/%2").arg(pathElement(program), options.value(QStringLiteral("session_handle_token")).toString());
    const QString request = requestPath(options);
    if (isBroken) {
        respond(program, request, FAILED);
        return QDBusObjectPath(request);
    }

    if (m_paths.contains(path)) {
        m_usedAgain.append(path);
    }
    m_paths.insert(path);

    auto *const session = new FakePortalSession(this);
    connect(session, &FakePortalSession::closed, this, [this, session, path] {
        const std::scoped_lock lock(m_mutex);
        m_sessions.remove(path);
        QDBusConnection(SERVICE).unregisterObject(path);
        session->deleteLater();
    });
    QDBusConnection(SERVICE).registerObject(path, session, QDBusConnection::ExportAllSlots);
    m_sessions.insert(path, {.program = program, .restoreToken = {}});
    respond(program, request, SUCCESS, {{QStringLiteral("session_handle"), path}});
    return QDBusObjectPath(request);
}

QDBusObjectPath FakePortal::SelectDevices(const QDBusObjectPath &session, const QVariantMap &options)
{
    const std::scoped_lock lock(m_mutex);
    const QString request = requestPath(options);
    const auto it = m_sessions.find(session.path());
    if (it == m_sessions.end()) {
        sendErrorReply(QDBusError::AccessDenied, QStringLiteral("Invalid session"));
        return {};
    }
    constexpr uint UNTIL_REVOKED = 2;
    it->devices = options.value(QStringLiteral("types")).toUInt();
    it->isPermissionKept = options.value(QStringLiteral("persist_mode")).toUInt() == UNTIL_REVOKED;
    it->restoreToken = options.value(QStringLiteral("restore_token")).toString();
    respond(it->program, request, SUCCESS);
    return QDBusObjectPath(request);
}

QDBusObjectPath FakePortal::Start(const QDBusObjectPath &session, const QString &, const QVariantMap &options)
{
    const std::scoped_lock lock(m_mutex);
    const Question question{.request = requestPath(options), .session = session.path()};
    const auto it = m_sessions.constFind(session.path());
    if (it == m_sessions.constEnd()) {
        sendErrorReply(QDBusError::AccessDenied, QStringLiteral("Invalid session"));
        return {};
    }
    if (m_tokens.contains(it->restoreToken)) {
        start(question);
        return QDBusObjectPath(question.request);
    }

    ++timesAsked;
    switch (user) {
    case User::Permits:
        start(question);
        break;
    case User::Refuses:
        refuse(question);
        break;
    case User::Hesitates:
        m_question = question;
        break;
    }
    return QDBusObjectPath(question.request);
}

void FakePortal::NotifyKeyboardKeysym(const QDBusObjectPath &session, const QVariantMap &, int keysym, uint state)
{
    const std::scoped_lock lock(m_mutex);
    constexpr uint KEYBOARD = 1;
    const auto it = m_sessions.constFind(session.path());
    if (it == m_sessions.constEnd() || !it->isStarted || it->devices != KEYBOARD) {
        sendErrorReply(QDBusError::AccessDenied, QStringLiteral("Invalid session"));
        return;
    }
    if (state == 0) {
        m_pressed.remove(keysym);
    } else {
        m_pressed.insert(keysym);
        m_typed.append(QChar(keysym));
        Q_EMIT characterTyped();
    }
}

QString FakePortal::requestPath(const QVariantMap &options) const
{
    return PATH + QStringLiteral("/request/%1/%2").arg(pathElement(message().service()), options.value(QStringLiteral("handle_token")).toString());
}

void FakePortal::respond(const QString &program, const QString &request, uint response, const QVariantMap &results)
{
    QDBusMessage answer = QDBusMessage::createTargetedSignal(program, request, QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"));
    answer << response << results;
    QDBusConnection(SERVICE).send(answer);
}

void FakePortal::start(const Question &question)
{
    const auto it = m_sessions.find(question.session);
    if (it == m_sessions.end()) {
        return;
    }
    it->isStarted = true;
    ++sessionsStarted;
    QVariantMap results{{QStringLiteral("devices"), it->devices}};
    if (it->isPermissionKept) {
        // The real portal keeps the token of a session that has been restored
        const QString token = m_tokens.contains(it->restoreToken) ? it->restoreToken : QStringLiteral("token-%1").arg(++m_lastToken);
        m_tokens.insert(token);
        results.insert(QStringLiteral("restore_token"), token);
    }
    respond(it->program, question.request, SUCCESS, results);
}

void FakePortal::refuse(const Question &question)
{
    // The real portal also closes the session
    const Session session = m_sessions.take(question.session);
    QDBusConnection(SERVICE).unregisterObject(question.session);
    respond(session.program, question.request, REFUSED);
}
