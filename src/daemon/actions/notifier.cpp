/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "notifier.h"

#include "oath_settings.h"

#include <KLocalizedString>
#include <KNotification>

#include <QDateTime>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;
using namespace std::chrono_literals;

namespace {

/**
 * Closes a notification that may have been sent only a moment ago.
 *
 * KNotification forgets the wish if the desktop has not told the number of the notification yet, and never closes one
 * that the desktop has refused. Without another try, a request for a touch could stay on the screen for good.
 *
 * The first try is not made at once either: KNotification sends a change of the text only 100 ms later, and the desktop
 * would take it for a new notification if that one was closed by then.
 */
void closeNotification(KNotification *notification)
{
    if (!notification) {
        return;
    }
    auto *const retry = new QTimer(notification);
    QObject::connect(retry, &QTimer::timeout, notification, [notification, triesLeft = 30] mutable {
        if (--triesLeft == 0) {
            notification->deleteLater();
        } else {
            notification->close();
        }
    });
    retry->start(150ms);
}

/// @param time 0 if there is no limit
QDeadlineTimer endAfter(std::chrono::seconds time)
{
    return time == 0s ? QDeadlineTimer(QDeadlineTimer::Forever) : QDeadlineTimer(time);
}

} // namespace

Countdown::Countdown(KNotification *notification, std::chrono::seconds time)
    : m_notification(notification)
    , m_end(endAfter(time))
{
    m_timer.setTimerType(Qt::PreciseTimer);  // otherwise it can come too early and show the same second twice
    connect(&m_timer, &QTimer::timeout, this, &Countdown::update);
}

void Countdown::show()
{
    if (m_notification) {
        update();
        m_notification->sendEvent();
        m_timer.start(1s);
    }
}

Countdown::~Countdown()
{
    closeNotification(m_notification);
}

void Countdown::setDetails(const QString &details)
{
    m_details = details;
    update();
}

void Countdown::restart(std::chrono::seconds time)
{
    m_end = endAfter(time);
    update();
}

void Countdown::update()
{
    if (!m_notification) {
        m_timer.stop();
        return;
    }
    QStringList lines;
    if (!m_details.isEmpty()) {
        lines << m_details.toHtmlEscaped();
    }
    if (!m_end.isForever()) {
        lines << i18n("Timeout in %1s", std::chrono::ceil<std::chrono::seconds>(m_end.remainingTimeAsDuration()).count());
    }
    m_notification->setText(lines.join(QLatin1StringView("<br/>")));
}

Notifier::Notifier(const OathSettings &settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
{
    m_codeTimer.setTimerType(Qt::PreciseTimer);
    m_codeTimer.setInterval(1s);
    connect(&m_codeTimer, &QTimer::timeout, this, &Notifier::updateCode);
}

Notifier::~Notifier() = default;  // The notifications are its children, and close when they are destroyed

void Notifier::showCode(const QString &accountName, const GenerateCodeResult &code, const DeviceModel &model, std::chrono::seconds duration)
{
    if (!m_settings.showNotifications()) {
        return;
    }
    m_code = code;
    m_codeEnd.setRemainingTime(duration);
    // Plasma refuses a new notification that repeats the last one within a second, but nothing is wrong with an update
    const bool isNew = m_codeNotification.isNull();
    if (isNew) {
        m_codeNotification = create(QStringLiteral("yubikey-oath"), accountName, model.iconName(), true);
        connect(m_codeNotification, &KNotification::closed, this, [this, notification = m_codeNotification.get()] {
            if (m_codeNotification == notification) {  // The desktop can need some time to close the last one
                m_codeNotification.clear();
            }
        });
    } else {
        m_codeNotification->setTitle(accountName);
        m_codeNotification->setIconName(model.iconName());
    }
    m_codeNotification->setText(codeText());
    if (isNew) {
        m_codeNotification->sendEvent();
    }
    m_codeTimer.start();
}

void Notifier::updateCode()
{
    if (m_codeNotification && !m_codeEnd.hasExpired()) {
        m_codeNotification->setText(codeText());
        return;
    }
    m_codeTimer.stop();
    m_code = {};
    closeNotification(m_codeNotification);
    m_codeNotification.clear();
}

QString Notifier::codeText() const
{
    if (m_code.validUntil == 0) {
        return i18nc("%1 is a one-time code", "%1 (copied)", m_code.code);
    }
    const qint64 validity = m_code.validUntil - QDateTime::currentSecsSinceEpoch();
    if (validity <= 0) {
        return i18nc("%1 is a one-time code", "%1 (copied) • expired", m_code.code);
    }
    return i18n("%1 (copied) • expires in %2s", m_code.code, validity);
}

void Notifier::showProblem(const QString &title, const QString &text)
{
    if (!m_settings.showNotifications()) {
        return;
    }
    KNotification *const notification = create(QStringLiteral("problem"), title, QString(), true);
    notification->setText(text.toHtmlEscaped());
    notification->sendEvent();
    // Critical, so that the user sees it at once. But the desktop never closes a critical notification by itself.
    QTimer::singleShot(10s, notification, [notification] { closeNotification(notification); });
}

void Notifier::showInfo(const QString &title, const QString &text)
{
    if (!m_settings.showNotifications()) {
        return;
    }
    KNotification *const notification = create(QStringLiteral("info"), title, QString(), false);
    notification->setText(text.toHtmlEscaped());
    notification->sendEvent();
}

std::unique_ptr<Countdown> Notifier::askForTouch(const QString &deviceName, const DeviceModel &model, std::chrono::seconds timeout,
                                                 bool canCancel)
{
    return countDown(QStringLiteral("touch"), i18n("Touch '%1'", deviceName), model.iconName(), timeout, canCancel);
}

std::unique_ptr<Countdown> Notifier::askForKey(const QString &deviceName, const DeviceModel &model, std::chrono::seconds timeout)
{
    return countDown(QStringLiteral("reconnect"), i18n("Connect '%1'", deviceName), model.iconName(), timeout, true);
}

std::unique_ptr<Countdown> Notifier::askToReleaseKeys(std::chrono::seconds timeout)
{
    return countDown(QStringLiteral("modifier"), i18n("Please release modifier keys"), QString(), timeout, false);
}

std::unique_ptr<Countdown> Notifier::countDown(const QString &event, const QString &title, const QString &iconName,
                                               std::chrono::seconds timeout, bool canCancel)
{
    KNotification *const notification = m_settings.showNotifications() ? create(event, title, iconName, true) : nullptr;
    const KNotificationAction *const cancel = notification && canCancel ? notification->addAction(i18n("Cancel")) : nullptr;

    std::unique_ptr<Countdown> countdown(new Countdown(notification, timeout));
    if (cancel) {
        connect(cancel, &KNotificationAction::activated, countdown.get(), &Countdown::cancelled);
    }

    // Plasma refuses a notification that repeats the last one within a second, and shows nothing at all then. That happens
    // if the user starts the same action twice, or takes the key away at once.
    const auto show = [this, title, countdown = countdown.get()] {
        m_lastQuestion = title;
        m_noRepetition.setRemainingTime(1100ms);
        countdown->show();
    };
    if (title == m_lastQuestion && !m_noRepetition.hasExpired()) {
        QTimer::singleShot(std::chrono::ceil<std::chrono::milliseconds>(m_noRepetition.remainingTimeAsDuration()), countdown.get(), show);
    } else {
        show();
    }
    return countdown;
}

KNotification *Notifier::create(const QString &event, const QString &title, const QString &iconName, bool isPersistent)
{
    auto *const notification = new KNotification(event, isPersistent ? KNotification::Persistent : KNotification::CloseOnTimeout, this);
    notification->setComponentName(QStringLiteral("krunner_yubikey"));
    notification->setTitle(title);
    if (!iconName.isEmpty()) {
        notification->setIconName(iconName);
        notification->setHint(QStringLiteral("image-path"), iconName);  // a big picture of the key
    }
    return notification;
}

} // namespace Daemon
} // namespace YubiKeyOath
