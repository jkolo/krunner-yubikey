/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "virtual_oath_device.h"

#include <QString>

/// A YubiKey 5, of which only the OATH application is enabled
class VirtualYubiKey : public VirtualOathDevice
{
public:
    /// @param id Eight bytes in hex: what SELECT tells about the key, and the salt of its password
    explicit VirtualYubiKey(const QString &id,
                            const YubiKeyOath::Shared::Version &firmware = YubiKeyOath::Shared::Version(5, 4, 3));

    /// @param password Empty to remove it
    void setPassword(const QString &password);
    /// @return Whether this is the password of the key. An empty one stands for a key without a password.
    [[nodiscard]] bool hasPassword(const QString &password) const;

protected:
    QByteArray execute(const Command &command) override;

private:
    Answer answerTo(const Command &command, Locker &locker);
    Answer select(const QByteArray &application);
    Answer validate(const QByteArray &data);
    Answer setCode(const QByteArray &data);
    Answer put(const QByteArray &data);
    Answer remove(const QByteArray &data);
    Answer list() const;
    Answer calculateOne(const QByteArray &data, Locker &locker);
    Answer calculateAll(const QByteArray &data);

    [[nodiscard]] QByteArray passwordKey(const QString &password) const;

    const QByteArray m_id;
    const YubiKeyOath::Shared::Version m_firmware;
    QByteArray m_passwordKey;
    QByteArray m_challenge;
};
