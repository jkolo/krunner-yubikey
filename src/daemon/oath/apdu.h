/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>

#include <optional>

namespace YubiKeyOath {
namespace Daemon {

/// A command to the selected application of a card (ISO 7816-4)
struct CommandApdu {
    static constexpr qsizetype MAX_DATA = 0xFF;

    quint8 instruction = 0;
    quint8 p1 = 0;
    quint8 p2 = 0;
    QByteArray data = {};      ///< at most MAX_DATA bytes
    bool expectsData = false;  ///< tells the card that it may answer with data. Without data of their own, commands always do.

    /// Command that selects the application with this identifier
    [[nodiscard]] static CommandApdu select(const QByteArray &application);

    /// @return Whether it selects an application. The OATH application has a command with the same instruction.
    [[nodiscard]] bool isSelect() const { return instruction == 0xA4 && p1 == 0x04; }

    [[nodiscard]] QByteArray toBytes() const;
};

/// The answer to a command
struct ResponseApdu {
    static constexpr quint16 SUCCESS = 0x9000;

    QByteArray data = {};
    quint16 statusWord = 0;

    /// @return Nothing if the status word is missing, which comes last
    [[nodiscard]] static std::optional<ResponseApdu> fromBytes(const QByteArray &bytes);

    [[nodiscard]] bool isSuccess() const { return statusWord == SUCCESS; }
};

} // namespace Daemon
} // namespace YubiKeyOath
