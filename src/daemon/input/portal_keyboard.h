/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QFuture>
#include <QObject>
#include <QPromise>
#include <QString>

#include <deque>
#include <expected>
#include <memory>
#include <optional>

#include "utils/secure_memory.h"

namespace YubiKeyOath {
namespace Daemon {

class PortalSession;
class SecretStorage;

/**
 * @brief Types into the window that has the focus
 *
 * xdg-desktop-portal does it and asks the user for permission the first time. It is told characters and not keys, so the
 * layout of the keyboard does not matter. Nothing here blocks: all answers come through the event loop.
 */
class PortalKeyboard : public QObject
{
    Q_OBJECT

public:
    enum class Problem {
        Refused,  ///< The user does not permit it
        Failed,   ///< There is no portal, or it reports an error
    };
    using Result = std::expected<void, Problem>;

    explicit PortalKeyboard(SecretStorage &secretStorage, QObject *parent = nullptr);
    ~PortalKeyboard() override;
    Q_DISABLE_COPY_MOVE(PortalKeyboard)

    /// Whether the session stays open. The desktop tells the user about every new one, and it takes a moment.
    void setPersistent(bool persistent);

    /// Opens the session beforehand, but only if that does not need a question to the user
    void prepare();

    /**
     * @param text What to type, only characters of ASCII
     * @return Tells when it is done. It can take any length of time, because the user may be asked. If it is canceled
     *         before that, nothing gets typed.
     */
    [[nodiscard]] QFuture<Result> type(const QString &text);

private:
    enum class State { Closed, Opening, Idle, Typing };

    struct Text {
        QString text;
        QPromise<Result> promise;
    };

    /// Does what is to be done next
    void advance();
    void openSession();
    void startSession();
    void closeSession();
    void onOpened(const QString &restoreToken);
    void onTyped();
    void onEnded(Problem problem);

    SecretStorage &m_secretStorage;
    std::unique_ptr<PortalSession> m_session;
    State m_state = State::Closed;
    bool m_persistent = true;
    bool m_isSessionUsed = false;  ///< It has typed something, so it may have ended since then
    /// With it the portal does not ask the user again. No value if it has not been looked up yet.
    std::optional<SecureMemory::SecureString> m_restoreToken;
    std::deque<Text> m_texts;      ///< Not typed yet. While State::Typing, the first one is in progress.
};

} // namespace Daemon
} // namespace YubiKeyOath
