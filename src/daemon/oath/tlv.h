/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QList>

#include <optional>

namespace YubiKeyOath {
namespace Daemon {

/// A field of a command or an answer
struct Tlv {
    quint8 tag = 0;
    QByteArray value = {};

    bool operator==(const Tlv &other) const = default;
};

/// Appends a field with its tag and length. From 128 on, the length takes more than one byte (BER).
void appendTlv(QByteArray &data, quint8 tag, QByteArrayView value);

/**
 * @brief Splits the data of an answer into its fields
 * @return Nothing if the last field is cut off
 *
 * Unlike in commands, every length is a single byte. YubiKeys send nothing that needs more, and a
 * Nitrokey does not switch to BER for long names (trussed-secrets-app, authenticator.rs).
 */
[[nodiscard]] std::optional<QList<Tlv>> parseTlvs(QByteArrayView data);

/// @return The value of the first field with this tag
[[nodiscard]] std::optional<QByteArray> findTlv(const QList<Tlv> &fields, quint8 tag);

} // namespace Daemon
} // namespace YubiKeyOath
