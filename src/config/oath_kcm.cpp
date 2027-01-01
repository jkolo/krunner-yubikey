/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_kcm.h"

#include <KPluginFactory>

using YubiKeyOath::Config::OathKcm;

K_PLUGIN_CLASS_WITH_JSON(OathKcm, "kcm_krunner_yubikey.json")

namespace YubiKeyOath {
namespace Config {

// KRunner loads this module with the description of the search plugin, whose ID is another one. But the base class looks for
// the files from ui/ under the ID of the module.
OathKcm::OathKcm(QObject *parent, const KPluginMetaData &metaData)
    : KQuickManagedConfigModule(parent, KPluginMetaData(metaData.fileName()))
    , m_settings(new Shared::OathSettings(this))
    , m_devices(new DevicesModel(QDBusConnection::sessionBus(), this))
{
    // The window does not show these two, so nobody would notice that "Defaults" has changed them
    m_settings->removeItem(QStringLiteral("pcscRateLimitMs"));
    m_settings->removeItem(QStringLiteral("persistPortalSession"));
}

} // namespace Config
} // namespace YubiKeyOath

#include "oath_kcm.moc"
