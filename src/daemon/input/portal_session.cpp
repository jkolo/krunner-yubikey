/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "portal_session.h"

#include "logging_categories.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QRandomGenerator>
#include <QTimer>

#include <chrono>

namespace YubiKeyOath {
namespace Daemon {
using namespace std::chrono_literals;

namespace {

constexpr QLatin1StringView PATH("/org/freedesktop/portal/desktop");
constexpr QLatin1StringView SESSION("org.freedesktop.portal.Session");
constexpr QLatin1StringView REMOTE_DESKTOP("org.freedesktop.portal.RemoteDesktop");

constexpr uint PRESSED = 1;
constexpr uint RELEASED = 0;
constexpr std::chrono::milliseconds KEY_PAUSE = 2ms;  // Some programs miss keys that follow each other faster

/// @return Part of the path of an object that the portal makes for us. It must be another one each time, or else a late
///         message about the last object would reach the next one.
QString newToken()
{
    return QStringLiteral("oath%1").arg(QRandomGenerator::global()->generate());
}

} // namespace

PortalRequest::PortalRequest(QObject *parent)
    : QObject(parent)
    , m_token(newToken())
{
    // The path is known in advance, so that nobody misses an answer that comes at once
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString program = bus.baseService().sliced(1).replace(QLatin1Char('.'), QLatin1Char('_'));
    bus.connect(PortalKeyboard::SERVICE, PATH + QStringLiteral("/request/%1/%2").arg(program, m_token),
                QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                this, SIGNAL(answered(uint,QVariantMap)));
}

PortalSession::PortalSession() = default;

PortalSession::~PortalSession()
{
    if (!m_path.isEmpty()) {
        QDBusMessage close = QDBusMessage::createMethodCall(PortalKeyboard::SERVICE, m_path, SESSION, QStringLiteral("Close"));
        close.setAutoStartService(false);  // A portal that has crashed does not know the session any more
        QDBusConnection::sessionBus().send(close);
    }
}

void PortalSession::open(const QString &restoreToken)
{
    ask(QStringLiteral("CreateSession"), {}, {{QStringLiteral("session_handle_token"), newToken()}}, [this, restoreToken](const QVariantMap &created) {
        m_path = created.value(QStringLiteral("session_handle")).toString();
        QDBusConnection::sessionBus().connect(PortalKeyboard::SERVICE, m_path, SESSION, QStringLiteral("Closed"), this, SLOT(onClosed()));
        selectKeyboard(restoreToken);
    });
}

void PortalSession::selectKeyboard(const QString &restoreToken)
{
    constexpr uint KEYBOARD = 1;
    constexpr uint UNTIL_REVOKED = 2;
    QVariantMap options{{QStringLiteral("types"), KEYBOARD}, {QStringLiteral("persist_mode"), UNTIL_REVOKED}};
    if (!restoreToken.isEmpty()) {
        options.insert(QStringLiteral("restore_token"), restoreToken);
    }
    ask(QStringLiteral("SelectDevices"), {QVariant::fromValue(QDBusObjectPath(m_path))}, options, [this](const QVariantMap &) {
        const QString noParentWindow;
        ask(QStringLiteral("Start"), {QVariant::fromValue(QDBusObjectPath(m_path)), noParentWindow}, {}, [this](const QVariantMap &started) {
            Q_EMIT opened(started.value(QStringLiteral("restore_token")).toString());
        });
    });
}

void PortalSession::onClosed()
{
    qCDebug(TextInputLog) << "PortalSession: The desktop has closed the session";
    m_path.clear();
    m_keys.clear();
    Q_EMIT ended(PortalKeyboard::Problem::Failed);
}

void PortalSession::type(const QString &text, const std::function<bool()> &isWanted)
{
    m_isAnythingTyped = false;
    m_isWanted = isWanted;
    m_keys.clear();
    for (const QChar character : text) {
        // Characters of ASCII have the same numbers as their keysyms
        m_keys << Key{.keysym = character.unicode(), .state = PRESSED} << Key{.keysym = character.unicode(), .state = RELEASED};
    }
    sendNextKey();
}

void PortalSession::sendNextKey()
{
    // What is pressed has to be released in any case
    if (!m_keys.isEmpty() && m_keys.first().state == PRESSED && !m_isWanted()) {
        m_keys.clear();
    }
    if (m_keys.isEmpty()) {
        Q_EMIT typed();
        return;
    }
    const Key key = m_keys.takeFirst();
    const QVariantMap noOptions;
    call(QStringLiteral("NotifyKeyboardKeysym"), {QVariant::fromValue(QDBusObjectPath(m_path)), noOptions, key.keysym, key.state}, [this] {
        m_isAnythingTyped = true;
        QTimer::singleShot(KEY_PAUSE, Qt::PreciseTimer, this, &PortalSession::sendNextKey);
    });
}

void PortalSession::ask(const QString &method, QVariantList arguments, QVariantMap options, const std::function<void(const QVariantMap &)> &next)
{
    auto *const request = new PortalRequest(this);
    connect(request, &PortalRequest::answered, this, [this, request, method, next](uint response, const QVariantMap &results) {
        request->deleteLater();
        if (response == 0) {
            next(results);
            return;
        }
        qCWarning(TextInputLog) << "PortalSession:" << method << "has been answered with" << response;
        constexpr uint REFUSED = 1;
        Q_EMIT ended(response == REFUSED ? PortalKeyboard::Problem::Refused : PortalKeyboard::Problem::Failed);
    });

    options.insert(QStringLiteral("handle_token"), request->token());
    arguments.append(options);
    call(method, arguments, [] {});
}

void PortalSession::call(const QString &method, const QVariantList &arguments, const std::function<void()> &next)
{
    QDBusMessage message = QDBusMessage::createMethodCall(PortalKeyboard::SERVICE, PATH, REMOTE_DESKTOP, method);
    message.setArguments(arguments);
    const auto *const watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, method, next](QDBusPendingCallWatcher *answer) {
        answer->deleteLater();
        if (answer->isError()) {
            qCWarning(TextInputLog) << "PortalSession:" << method << "has failed:" << answer->error().message();
            Q_EMIT ended(PortalKeyboard::Problem::Failed);
            return;
        }
        next();
    });
}

} // namespace Daemon
} // namespace YubiKeyOath
