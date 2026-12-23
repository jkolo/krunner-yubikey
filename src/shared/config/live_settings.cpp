/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "live_settings.h"

#include <KDirWatch>

#include <QStandardPaths>

namespace YubiKeyOath {
namespace Shared {

LiveSettings::LiveSettings(QObject *parent)
    : OathSettings(parent)
{
    const QString file = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QLatin1Char('/') + config()->name();
    const auto reload = [this, file](const QString &path) {
        if (path == file) {
            load();
        }
    };
    KDirWatch *const watch = KDirWatch::self();
    connect(watch, &KDirWatch::created, this, reload);
    connect(watch, &KDirWatch::dirty, this, reload);
    connect(watch, &KDirWatch::deleted, this, reload);
    watch->addFile(file);
    load();
}

} // namespace Shared
} // namespace YubiKeyOath
