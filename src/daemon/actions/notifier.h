/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDeadlineTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <chrono>
#include <memory>

#include "types/device_model.h"
#include "types/yubikey_value_types.h"

class KNotification;

namespace YubiKeyOath {
namespace Shared {
class OathSettings;
}

namespace Daemon {

/**
 * @brief Asks the user for something and shows how much time is left
 *
 * The notification closes when this object is destroyed. It is up to the owner what happens when the time is over,
 * because time also passes if the user has switched off the notifications.
 */
class Countdown : public QObject
{
    Q_OBJECT

public:
    ~Countdown() override;
    Q_DISABLE_COPY_MOVE(Countdown)

    /// Changes the text above the remaining time
    void setDetails(const QString &details);
    /// Counts from the beginning again
    /// @param time 0 if there is no limit
    void restart(std::chrono::seconds time);

Q_SIGNALS:
    /// The user has clicked "Cancel". Closing the notification in another way cancels nothing.
    void cancelled();

private:
    friend class Notifier;
    /// @param notification Not sent yet, or nullptr to show nothing
    /// @param time 0 if there is no limit. It already runs before show().
    Countdown(KNotification *notification, std::chrono::seconds time);

    void show();
    void update();

    QPointer<KNotification> m_notification;
    QDeadlineTimer m_end;
    QTimer m_timer;
    QString m_details;
};

/**
 * @brief Everything that the daemon tells the user with notifications
 *
 * Each kind is an event in krunner_yubikey.notifyrc, so that the user can switch it off in the System Settings. The
 * setting ShowNotifications switches off all of them.
 */
class Notifier : public QObject
{
    Q_OBJECT

public:
    /// @param settings has to outlive this object
    explicit Notifier(const Shared::OathSettings &settings, QObject *parent = nullptr);
    ~Notifier() override;  ///< Closes all notifications
    Q_DISABLE_COPY_MOVE(Notifier)

    /// Shows a code that is in the clipboard now. There is only one such notification, so a new code replaces the last one.
    /// @param duration How long it stays on the screen
    void showCode(const QString &accountName, const Shared::GenerateCodeResult &code, const Shared::DeviceModel &model,
                  std::chrono::seconds duration);
    /// Something that the user has asked for did not work
    void showProblem(const QString &title, const QString &text);
    void showInfo(const QString &title, const QString &text);

    /// @param timeout 0 if there is no limit
    /// @param canCancel Whether the user can say that they do not want to touch the key
    [[nodiscard]] std::unique_ptr<Countdown> askForTouch(const QString &deviceName, const Shared::DeviceModel &model, std::chrono::seconds timeout,
                                                         bool canCancel = true);
    [[nodiscard]] std::unique_ptr<Countdown> askForKey(const QString &deviceName, const Shared::DeviceModel &model, std::chrono::seconds timeout);
    /// Countdown::setDetails() shows which keys of the keyboard it is about
    [[nodiscard]] std::unique_ptr<Countdown> askToReleaseKeys(std::chrono::seconds timeout);

private:
    /// @param iconName Empty for the icon of this program
    [[nodiscard]] KNotification *create(const QString &event, const QString &title, const QString &iconName, bool isPersistent);
    [[nodiscard]] std::unique_ptr<Countdown> countDown(const QString &event, const QString &title, const QString &iconName,
                                                       std::chrono::seconds timeout, bool canCancel);
    void updateCode();
    [[nodiscard]] QString codeText() const;

    const Shared::OathSettings &m_settings;
    QPointer<KNotification> m_codeNotification;
    Shared::GenerateCodeResult m_code;
    QDeadlineTimer m_codeEnd;
    QTimer m_codeTimer;
    QString m_lastQuestion;
    QDeadlineTimer m_noRepetition;  ///< Until then, the desktop refuses the last question
};

} // namespace Daemon
} // namespace YubiKeyOath
