/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_error.h"

#include <QMetaEnum>

namespace YubiKeyOath {
namespace Daemon {

QDebug operator<<(QDebug debug, const OathError &error)
{
    const QDebugStateSaver saver(debug);
    debug.nospace().noquote() << QMetaEnum::fromType<OathError::Kind>().valueToKey(static_cast<int>(error.kind));
    if (error.code != 0) {
        debug << " (0x" << Qt::hex << error.code << ')';
    }
    return debug;
}

QString errorName(const OathError &error)
{
    return QStringLiteral("pl.jkolo.yubikey.oath.Error.")
        + QLatin1StringView(QMetaEnum::fromType<OathError::Kind>().valueToKey(static_cast<int>(error.kind)));
}

} // namespace Daemon
} // namespace YubiKeyOath
