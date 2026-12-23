/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "live_settings.h"

#include <KDirWatch>

#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>

namespace YubiKeyOath {
namespace Shared {

LiveSettings::LiveSettings(QObject *parent)
    : OathSettings(parent)
{
    const QString file = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QLatin1Char('/') + config()->name();
    const QStringList paths = {file, QFileInfo(file).canonicalFilePath()};  // KDirWatch does not follow links
    const auto reload = [this, paths](const QString &path) {
        if (paths.contains(path)) {
            load();
        }
    };
    KDirWatch *const watch = KDirWatch::self();
    connect(watch, &KDirWatch::created, this, reload);
    connect(watch, &KDirWatch::dirty, this, reload);
    connect(watch, &KDirWatch::deleted, this, reload);
    for (const QString &path : paths) {
        watch->addFile(path);
    }
    load();
}

} // namespace Shared
} // namespace YubiKeyOath
