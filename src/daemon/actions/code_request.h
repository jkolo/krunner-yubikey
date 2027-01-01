/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDeadlineTimer>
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
    OathDeviceManager &devices;
    CredentialService &credentials;
    OathDatabase &database;
    const Shared::OathSettings &settings;
    Notifier &notifier;
    ClipboardManager &clipboard;
    PortalKeyboard &keyboard;
    ModifierKeys &modifierKeys;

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
    CodeRequest(const ActionTools &tools, Action action, const QString &deviceId, const QString &credentialName);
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

    void calculate();
    void waitForTouch();
    void onNoCode(const OathError &error);
    /// @param reason Why there was no code. The user gets to know it if the key does not come back in time.
    void waitForKey(const OathError &reason);
    void deliver(const Shared::GenerateCodeResult &code);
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
    std::optional<QDeadlineTimer> m_keyDeadline;  ///< Counts from when the key was missing first
    QPointer<const OathDevice> m_device;  ///< What was to calculate the code. Only to compare it with the one that is there now.
    std::shared_ptr<CodeCalculation> m_calculation;
    std::unique_ptr<Countdown> m_countdown;
    QFuture<PortalKeyboard::Result> m_typing;
    std::unique_ptr<QObject> m_scope;
};

} // namespace Daemon
} // namespace YubiKeyOath
