/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "devices_model.h"
#include "oath_settings.h"

#include <KQuickManagedConfigModule>

namespace YubiKeyOath {
namespace Config {

/// Settings window, which KRunner opens from its list of search plugins. ui/main.qml shows it.
class OathKcm : public KQuickManagedConfigModule
{
    Q_OBJECT
    Q_PROPERTY(YubiKeyOath::Shared::OathSettings *settings READ settings CONSTANT)
    Q_PROPERTY(YubiKeyOath::Config::DevicesModel *devices READ devices CONSTANT)

public:
    OathKcm(QObject *parent, const KPluginMetaData &metaData);

    [[nodiscard]] Shared::OathSettings *settings() const { return m_settings; }
    [[nodiscard]] DevicesModel *devices() const { return m_devices; }

private:
    Shared::OathSettings *m_settings;  ///< The base class loads and saves it, because it is a child of this object
    DevicesModel *m_devices;
};

} // namespace Config
} // namespace YubiKeyOath
