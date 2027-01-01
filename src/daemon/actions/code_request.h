/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFuture>
#include <QObject>
#include <QPointer>
#include <QString>

#include <chrono>
#include <memory>
#include <optional>

#include "input/portal_keyboard.h"
#include "oath_error.h"
#include "types/device_model.h"
#include "types/yubikey_value_types.h"

namespace YubiKeyOath {
namespace Shared {
class OathSettings;
}

namespace Daemon {

class ClipboardManager;
class CodeCalculation;
class Countdown;
class CredentialService;
class ModifierKeys;
class Notifier;
class OathDatabase;
class OathDevice;
class OathDeviceManager;

/// What an action works with
struct ActionTools {
    OathDeviceManager *devices = nullptr;
    CredentialService *credentials = nullptr;
    OathDatabase *database = nullptr;
    const Shared::OathSettings *settings = nullptr;
    Notifier *notifier = nullptr;
    ClipboardManager *clipboard = nullptr;
    PortalKeyboard *keyboard = nullptr;
    ModifierKeys *modifierKeys = nullptr;

    /// How long something else can keep the key busy. Later, nobody expects the code any more. Longer than a key waits for
    /// a touch, because another application may be waiting for one.
    std::chrono::milliseconds keyTimeout = std::chrono::seconds(20);
    /// How long KRunner can take to close and to give the focus back, once it has told us what the user has chosen
    std::chrono::milliseconds focusDelay = std::chrono::milliseconds(100);
    /// How long the user can hold keys like Shift, which a typed code must not meet
    std::chrono::milliseconds modifierKeysTimeout = std::chrono::seconds(15);
    /// How long the desktop can take to type. It may be asking the user for permission.
    std::chrono::milliseconds typingTimeout = std::chrono::seconds(30);
};

/**
 * @brief The wish of the user to have one code in the clipboard or in a window
 *
 * It waits for everything that is missing: the key, a touch, the release of modifier keys, the permission to type. Each
 * of these states has a scope of its own, which ends with the state. So whatever comes too late reaches nobody.
 */
class CodeRequest : public QObject
{
    Q_OBJECT

public:
    enum class Action : quint8 {
        Copy,
        Type,  ///< Copies the code if nobody can type it
    };

    /// @param tools has to outlive this object
    CodeRequest(const ActionTools &tools, Action action, QString deviceId, QString credentialName);
    ~CodeRequest() override;
    Q_DISABLE_COPY_MOVE(CodeRequest)

    void start();
    /// The key goes on waiting for a touch, but nobody gets the code. Emits finished().
    void cancel();

Q_SIGNALS:
    /// The request does nothing more. The user already knows of errors.
    void finished(const OathResult<void> &result);

private:
    /// Ends the last state
    /// @return The scope of the new one, for its connections and timers
    [[nodiscard]] QObject *enterState();
    /// Replaces the limit that the state has until now
    /// @param time 0 if there is no limit
    void limitState(std::chrono::milliseconds time, OathError::Kind error);
    /// The code is of no use any more, unless it is already there
    void giveUpCalculation();

    void calculate();
    /// Stays in the state
    void askKey();
    void waitForTouch();
    /// A key waits for about 15 seconds, and the user may have chosen to wait longer
    /// @return Whether the key is to wait once more, after it has given up
    [[nodiscard]] bool canAskAgainForTouch() const;
    void onNoCode(const OathError &error);
    /// @param reason Why there was no code. The user gets to know it if the key does not come back in time.
    void waitForKey(const OathError &reason);
    void deliver(const Shared::GenerateCodeResult &code);
    void waitForFocus(const Shared::GenerateCodeResult &code);
    void waitForModifierKeys(const Shared::GenerateCodeResult &code);
    void showPressedKeys();
    void type(const Shared::GenerateCodeResult &code);
    void copy(const Shared::GenerateCodeResult &code);
    /// The user gets the code in another way than they wanted
    void copyInstead(const Shared::GenerateCodeResult &code, const QString &reason);
    void fail(const OathError &error);
    void fail(const OathError &error, const QString &text);
    void finish(const OathResult<void> &result);

    ActionTools m_tools;
    Action m_action;
    QString m_deviceId;
    QString m_credentialName;
    QString m_accountName;  ///< For the user
    QString m_deviceName;
    Shared::DeviceModel m_model;
    QDeadlineTimer m_focusDeadline;
    std::optional<QDeadlineTimer> m_keyDeadline;  ///< Counts from when the key was missing first, until it is there again
    QDeadlineTimer m_touchDeadline;  ///< Has expired if the key decides how long it waits
    QElapsedTimer m_sinceKeyWasAsked;
    QPointer<const OathDevice> m_device;  ///< What was to calculate the code. Only to compare it with the one that is there now.
    std::shared_ptr<CodeCalculation> m_calculation;
    std::unique_ptr<Countdown> m_countdown;
    QFuture<PortalKeyboard::Result> m_typing;
    std::unique_ptr<QObject> m_scope;
    std::unique_ptr<QObject> m_limit;  ///< Scope of the timer that ends the state
};

} // namespace Daemon
} // namespace YubiKeyOath
