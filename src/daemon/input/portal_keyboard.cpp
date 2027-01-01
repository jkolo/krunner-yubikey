/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "portal_keyboard.h"

#include "logging_categories.h"
#include "storage/secret_storage.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QList>
#include <QRandomGenerator>
#include <QTimer>
#include <QVariantMap>

#include <chrono>
#include <functional>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

namespace {

constexpr QLatin1StringView SERVICE("org.freedesktop.portal.Desktop");
constexpr QLatin1StringView PATH("/org/freedesktop/portal/desktop");

/**
 * @brief One question to the portal, whose answer comes later with a signal
 *
 * https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Request.html
 */
class PortalRequest : public QObject
{
    Q_OBJECT

public:
    explicit PortalRequest(QObject *parent)
        : QObject(parent)
        , m_token(QStringLiteral("oath%1").arg(QRandomGenerator::global()->generate()))
    {
        // The path is known in advance, so that nobody misses an answer that comes at once
        QDBusConnection bus = QDBusConnection::sessionBus();
        const QString program = bus.baseService().sliced(1).replace(QLatin1Char('.'), QLatin1Char('_'));
        bus.connect(SERVICE, PATH + QStringLiteral("/request/%1/%2").arg(program, m_token),
                    QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                    this, SIGNAL(answered(uint,QVariantMap)));
    }

    [[nodiscard]] const QString &token() const { return m_token; }

Q_SIGNALS:
    void answered(uint response, const QVariantMap &results);

private:
    QString m_token;
};

} // namespace

/// One session with the portal. It can be used neither before opened() nor after ended().
class PortalSession : public QObject
{
    Q_OBJECT

public:
    PortalSession() = default;
    ~PortalSession() override
    {
        if (!m_path.isEmpty()) {
            QDBusConnection::sessionBus().send(QDBusMessage::createMethodCall(SERVICE, m_path, INTERFACE, QStringLiteral("Close")));
        }
    }
    Q_DISABLE_COPY_MOVE(PortalSession)

    /// @param restoreToken From an earlier session. With it, the portal does not ask the user again.
    void open(const QString &restoreToken)
    {
        ask(QStringLiteral("CreateSession"), {}, {{QStringLiteral("session_handle_token"), QStringLiteral("oath")}},
            [this, restoreToken](const QVariantMap &created) {
                m_path = created.value(QStringLiteral("session_handle")).toString();
                QDBusConnection::sessionBus().connect(SERVICE, m_path, INTERFACE, QStringLiteral("Closed"), this, SLOT(onClosed()));
                selectKeyboard(restoreToken);
            });
    }

    void type(const QString &text)
    {
        m_isAnythingTyped = false;
        m_keys.clear();
        for (const QChar character : text) {
            // Characters of ASCII have the same numbers as their keysyms
            m_keys << Key{.keysym = character.unicode(), .state = PRESSED} << Key{.keysym = character.unicode(), .state = RELEASED};
        }
        sendNextKey();
    }

    /// Whether at least one key of the last text has been accepted
    [[nodiscard]] bool isAnythingTyped() const { return m_isAnythingTyped; }

Q_SIGNALS:
    void opened(const QString &restoreToken);
    void typed();
    void ended(PortalKeyboard::Problem problem);

private Q_SLOTS:
    void onClosed()
    {
        qCDebug(TextInputLog) << "PortalSession: The desktop has closed the session";
        m_path.clear();
        Q_EMIT ended(PortalKeyboard::Problem::Failed);
    }

private:
    static constexpr QLatin1StringView INTERFACE{"org.freedesktop.portal.Session"};
    static constexpr QLatin1StringView REMOTE_DESKTOP{"org.freedesktop.portal.RemoteDesktop"};
    static constexpr uint PRESSED = 1;
    static constexpr uint RELEASED = 0;
    /// Some programs miss keys that follow each other faster
    static constexpr std::chrono::milliseconds KEY_PAUSE{2};

    struct Key {
        int keysym = 0;
        uint state = PRESSED;
    };

    void selectKeyboard(const QString &restoreToken)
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

    /// Calls a method of the portal and goes on with the answer, unless the user refuses it or it fails
    void ask(const QString &method, QVariantList arguments, QVariantMap options, std::function<void(const QVariantMap &)> next)
    {
        auto *const request = new PortalRequest(this);
        connect(request, &PortalRequest::answered, this, [this, request, method, next = std::move(next)](uint response, const QVariantMap &results) {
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

    void sendNextKey()
    {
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

    void call(const QString &method, const QVariantList &arguments, std::function<void()> next)
    {
        QDBusMessage message = QDBusMessage::createMethodCall(SERVICE, PATH, REMOTE_DESKTOP, method);
        message.setArguments(arguments);
        auto *const watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, method, next = std::move(next)] {
            watcher->deleteLater();
            if (watcher->isError()) {
                qCWarning(TextInputLog) << "PortalSession:" << method << "has failed:" << watcher->error().message();
                Q_EMIT ended(PortalKeyboard::Problem::Failed);
                return;
            }
            next();
        });
    }

    QString m_path;       ///< of the object that the portal has made for this session
    QList<Key> m_keys;    ///< still to be sent
    bool m_isAnythingTyped = false;
};

PortalKeyboard::PortalKeyboard(SecretStorage &secretStorage, QObject *parent)
    : QObject(parent)
    , m_secretStorage(secretStorage)
{
    // A portal that is gone does not tell that its sessions are gone, too
    auto *const watcher = new QDBusServiceWatcher(SERVICE, QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForUnregistration, this);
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
    std::erase_if(m_texts, [](const Text &text) { return text.promise.isCanceled(); });
    if (m_texts.empty()) {
        if (!m_persistent) {
            closeSession();
        }
    } else if (m_state == State::Closed) {
        openSession();
    } else {
        m_state = State::Typing;
        m_session->type(m_texts.front().text);
    }
}

void PortalKeyboard::openSession()
{
    m_state = State::Opening;
    if (m_restoreToken) {
        startSession();
        return;
    }
    m_secretStorage.loadRestoreToken().then(this, [this](SecureMemory::SecureString token) {
        m_restoreToken = std::move(token);
        if (m_restoreToken->isEmpty() && m_texts.empty()) {
            m_state = State::Closed;  // Without a token the user would be asked, but nobody has to type anything
            return;
        }
        startSession();
    });
}

void PortalKeyboard::startSession()
{
    m_isSessionUsed = false;
    m_session = std::make_unique<PortalSession>();
    connect(m_session.get(), &PortalSession::opened, this, &PortalKeyboard::onOpened);
    connect(m_session.get(), &PortalSession::typed, this, &PortalKeyboard::onTyped);
    connect(m_session.get(), &PortalSession::ended, this, &PortalKeyboard::onEnded);
    m_session->open(m_restoreToken->data());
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
    if (!restoreToken.isEmpty() && restoreToken != m_restoreToken->data()) {
        m_restoreToken = SecureMemory::SecureString(restoreToken);
        m_secretStorage.saveRestoreToken(restoreToken);
    }
    m_state = State::Idle;
    advance();
}

void PortalKeyboard::onTyped()
{
    QPromise<Result> promise = std::move(m_texts.front().promise);
    m_texts.pop_front();
    m_isSessionUsed = true;
    m_state = State::Idle;
    advance();
    promise.addResult(Result());
    promise.finish();
}

void PortalKeyboard::onEnded(Problem problem)
{
    // It may have ended after the last text without a notice. Then nothing is wrong, and a new one helps.
    const bool isStale = m_state == State::Typing && m_isSessionUsed && !m_session->isAnythingTyped();
    closeSession();
    if (isStale) {
        advance();
        return;
    }
    if (problem == Problem::Refused && !m_restoreToken->isEmpty()) {
        m_restoreToken = SecureMemory::SecureString();
        m_secretStorage.saveRestoreToken(QString());  // so that prepare() does not ask again after every login
    }
    for (Text &text : std::exchange(m_texts, {})) {
        text.promise.addResult(std::unexpected(problem));
        text.promise.finish();
    }
}

} // namespace Daemon
} // namespace YubiKeyOath

#include "portal_keyboard.moc"
