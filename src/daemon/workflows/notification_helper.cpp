/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "notification_helper.h"
#include "config/configuration_provider.h"

#include <algorithm>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace NotificationHelper {

int calculateNotificationDuration(const ConfigurationProvider *config, qint64 validUntil)
{
    // Long enough to use the code, short enough to not leave it there.
    // Without a lower limit it could be 0, which means "forever" to the ClipboardManager.
    constexpr qint64 MIN_SECONDS = 10;
    constexpr qint64 MAX_SECONDS = 300;

    const qint64 validity = std::max(0LL, validUntil - QDateTime::currentSecsSinceEpoch());
    return static_cast<int>(std::clamp(validity + config->notificationExtraTime(), MIN_SECONDS, MAX_SECONDS));
}

TimerProgress calculateTimerProgress(
    const QDateTime &expirationTime,
    int totalSeconds)
{
    TimerProgress progress{};

    qint64 const now = QDateTime::currentSecsSinceEpoch();
    qint64 const expiration = expirationTime.toSecsSinceEpoch();

    progress.remainingSeconds = static_cast<int>(expiration - now);
    progress.totalSeconds = totalSeconds;
    progress.expired = progress.remainingSeconds <= 0;

    if (progress.expired) {
        progress.progressPercent = 0;
        progress.remainingSeconds = 0;
    } else {
        progress.progressPercent = (progress.remainingSeconds * 100) / totalSeconds;
    }

    return progress;
}

} // namespace NotificationHelper

} // namespace Daemon
} // namespace YubiKeyOath
