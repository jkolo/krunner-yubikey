/*
 * SPDX-FileCopyrightText: 2025 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "secure_memory.h"

#include <cstring>

namespace YubiKeyOath {
namespace Daemon {

void SecureMemory::wipeString(QString &str)
{
    if (str.isEmpty()) {
        return;
    }

    QChar *data = str.data();  // a copy if somebody else uses the same string
    const qsizetype length = str.length();
    explicit_bzero(data, static_cast<size_t>(length) * sizeof(QChar));
    str.clear();
}

} // namespace Daemon
} // namespace YubiKeyOath
