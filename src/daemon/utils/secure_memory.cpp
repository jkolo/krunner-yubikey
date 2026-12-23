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

    // QString uses UTF-16 internally (QChar is 2 bytes)
    // We need to wipe the underlying data buffer

    // Get mutable data pointer (detaches if shared)
    QChar *data = str.data();
    const qsizetype length = str.length();

    // Wipe the character buffer
    explicit_bzero(data, static_cast<size_t>(length) * sizeof(QChar));

    // Clear the string (deallocates)
    str.clear();
}

void SecureMemory::wipeByteArray(QByteArray &data)
{
    if (data.isEmpty()) {
        return;
    }

    // Get mutable data pointer (detaches if shared)
    char *ptr = data.data();
    const qsizetype size = data.size();

    // Wipe the buffer
    explicit_bzero(ptr, static_cast<size_t>(size));

    // Clear the array (deallocates)
    data.clear();
}

} // namespace Daemon
} // namespace YubiKeyOath
