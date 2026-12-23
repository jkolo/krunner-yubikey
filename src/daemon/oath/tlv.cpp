/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "tlv.h"

#include <algorithm>

namespace YubiKeyOath {
namespace Daemon {

void appendTlv(QByteArray &data, quint8 tag, QByteArrayView value)
{
    const qsizetype length = value.size();
    Q_ASSERT(length <= 0xFFFF);
    data += static_cast<char>(tag);
    if (length > 0xFF) {
        data += '\x82';  // two bytes follow
        data += static_cast<char>(length >> 8);
    } else if (length > 0x7F) {
        data += '\x81';  // one byte follows
    }
    data += static_cast<char>(length & 0xFF);
    data += value;
}

std::optional<QList<Tlv>> parseTlvs(QByteArrayView data)
{
    QList<Tlv> fields;
    while (!data.isEmpty()) {
        if (data.size() < 2) {
            return std::nullopt;
        }
        const auto tag = static_cast<quint8>(data[0]);
        const auto length = static_cast<quint8>(data[1]);
        data = data.sliced(2);
        if (data.size() < length) {
            return std::nullopt;
        }
        fields.append({.tag = tag, .value = data.first(length).toByteArray()});
        data = data.sliced(length);
    }
    return fields;
}

std::optional<QByteArray> findTlv(const QList<Tlv> &fields, quint8 tag)
{
    const auto field = std::ranges::find(fields, tag, &Tlv::tag);
    return field == fields.end() ? std::nullopt : std::optional(field->value);
}

} // namespace Daemon
} // namespace YubiKeyOath
