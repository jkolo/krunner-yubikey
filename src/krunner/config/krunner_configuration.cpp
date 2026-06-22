/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "krunner_configuration.h"
#include <QDebug>
#include <KConfigGroup>
#include <KConfig>
#include <KSharedConfig>
#include <QStandardPaths>
#include <QFile>

namespace YubiKeyOath {
namespace Runner {
using namespace YubiKeyOath::Shared;

KRunnerConfiguration::KRunnerConfiguration(QObject *parent)
    : QObject(parent)
    , m_config(KSharedConfig::openConfig(QStringLiteral("yubikey-oathrc")))
    , m_configGroup(m_config->group(QStringLiteral("General")))
    , m_fileWatcher(new QFileSystemWatcher(this))
{
    // Get config file path
    const QString configPath = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
                        + QStringLiteral("/yubikey-oathrc");

    qDebug() << "KRunnerConfiguration: Watching config file:" << configPath;

    // Watch config file for changes
    if (QFile::exists(configPath)) {
        m_fileWatcher->addPath(configPath);
    }

    // Connect file change signal
    connect(m_fileWatcher, &QFileSystemWatcher::fileChanged,
            this, &KRunnerConfiguration::onConfigFileChanged);
}

void KRunnerConfiguration::reload()
{
    m_config->reparseConfiguration();
    m_configGroup = m_config->group(QStringLiteral("General"));
    Q_EMIT configurationChanged();
}

bool KRunnerConfiguration::showNotifications() const
{
    return readConfigEntry(ConfigKeys::SHOW_NOTIFICATIONS, true);
}

bool KRunnerConfiguration::showUsername() const
{
    return readConfigEntry(ConfigKeys::SHOW_USERNAME, true);
}

bool KRunnerConfiguration::showCode() const
{
    // Default matches DaemonConfiguration::showCode() (false) — keep them in sync (TASK-046).
    return readConfigEntry(ConfigKeys::SHOW_CODE, false);
}

bool KRunnerConfiguration::showDeviceName() const
{
    // Default matches DaemonConfiguration::showDeviceName() (false) — keep them in sync (TASK-046).
    return readConfigEntry(ConfigKeys::SHOW_DEVICE_NAME, false);
}

bool KRunnerConfiguration::showDeviceNameOnlyWhenMultiple() const
{
    return readConfigEntry(ConfigKeys::SHOW_DEVICE_NAME_ONLY_WHEN_MULTIPLE, true);
}

int KRunnerConfiguration::touchTimeout() const
{
    // Default matches DaemonConfiguration::touchTimeout() (10) — keep them in sync (TASK-046).
    return readConfigEntry(ConfigKeys::TOUCH_TIMEOUT, 10);
}

int KRunnerConfiguration::notificationExtraTime() const
{
    // Default matches DaemonConfiguration::notificationExtraTime() (15) — keep them in sync (TASK-046).
    return readConfigEntry(ConfigKeys::NOTIFICATION_EXTRA_TIME, 15);
}

QString KRunnerConfiguration::primaryAction() const
{
    return readConfigEntry(ConfigKeys::PRIMARY_ACTION, QStringLiteral("copy"));
}

int KRunnerConfiguration::deviceReconnectTimeout() const
{
    return readConfigEntry(ConfigKeys::DEVICE_RECONNECT_TIMEOUT, 30);
}

bool KRunnerConfiguration::enableCredentialsCache() const
{
    // INTENTIONAL divergence: krunner defaults to true (offline cache for instant
    // results), DaemonConfiguration defaults to false. This is the ONLY config
    // default that legitimately differs between the two providers (TASK-046).
    return readConfigEntry(ConfigKeys::ENABLE_CREDENTIALS_CACHE, true);
}

int KRunnerConfiguration::credentialSaveRateLimit() const
{
    return readConfigEntry(ConfigKeys::CREDENTIAL_SAVE_RATE_LIMIT_MS, 1000);
}

int KRunnerConfiguration::pcscRateLimitMs() const
{
    // NOTE: PC/SC rate limiting is primarily used by daemon, not KRunner
    // Default 0 = no delay (matches daemon default)
    return readConfigEntry(ConfigKeys::PCSC_RATE_LIMIT_MS, 0);
}

bool KRunnerConfiguration::persistPortalSession() const
{
    // NOTE: Portal session persistence is primarily used by daemon, not KRunner
    return readConfigEntry(ConfigKeys::PERSIST_PORTAL_SESSION, true);
}

void KRunnerConfiguration::onConfigFileChanged(const QString &path)
{
    qDebug() << "KRunnerConfiguration: Config file changed:" << path;

    // Reload configuration from file
    reload();

    // Re-add file to watch list (QFileSystemWatcher removes it after change on some systems)
    if (!m_fileWatcher->files().contains(path)) {
        m_fileWatcher->addPath(path);
    }
}

} // namespace Runner
} // namespace YubiKeyOath
