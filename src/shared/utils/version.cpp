/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "version.h"

#include <QStringList>

namespace YubiKeyOath {
namespace Shared {

QString Version::toString() const
{
    return QStringLiteral("%1.%2.%3").arg(m_major).arg(m_minor).arg(m_patch);
}

Version Version::fromString(const QString &text)
{
    const QStringList parts = text.split(QLatin1Char('.'));
    if (parts.size() != 3) {
        return {};
    }
    bool isMajorValid = false;
    bool isMinorValid = false;
    bool isPatchValid = false;
    const Version version(parts.at(0).toInt(&isMajorValid), parts.at(1).toInt(&isMinorValid), parts.at(2).toInt(&isPatchValid));
    return isMajorValid && isMinorValid && isPatchValid ? version : Version();
}

} // namespace Shared
} // namespace YubiKeyOath
