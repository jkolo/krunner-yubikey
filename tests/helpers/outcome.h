/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "daemon/oath_error.h"

#include <QString>

namespace YubiKeyOath {
namespace Daemon {

/// @return "success" or the error, so that QCOMPARE shows what went wrong
template<class T>
QString outcome(const OathResult<T> &result)
{
    return result ? QStringLiteral("success") : QDebug::toString(result.error());
}

} // namespace Daemon
} // namespace YubiKeyOath
