/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "virtual_oath_device.h"

#include <QString>

/**
 * @brief A Nitrokey 3 without a PIN
 *
 * What differs from a YubiKey, in every firmware that was released up to 1.8.2:
 * - It knows no passwords and no CALCULATE ALL, and it cannot calculate with SHA-512.
 * - LIST can tell which accounts need a touch, and it also lists entries that give no codes, such as
 *   saved passwords. Such an entry can be added with a type that is not in OathType.
 * - It waits for a touch before it deletes an account or adds one that needs a touch.
 * - An answer that is longer than the command allows has to be fetched with GET RESPONSE.
 */
class VirtualNitrokey : public VirtualOathDevice
{
public:
    /// @param id Eight bytes in hex that SELECT tells. The daemon uses the serial number instead.
    /// @param application Version of the application, which is 4.x.y in SELECT for 0.x.y
    explicit VirtualNitrokey(const QString &id,
                             const YubiKeyOath::Shared::Version &application = YubiKeyOath::Shared::Version(4, 13, 0),
                             quint32 serialNumber = 0x218A715F);

protected:
    QByteArray execute(const Command &command) override;

private:
    Answer answerTo(const Command &command, Locker &locker);
    Answer select() const;
    Answer put(const QByteArray &data, Locker &locker);
    Answer remove(const QByteArray &data, Locker &locker);
    Answer list(const QByteArray &data) const;
    Answer calculateOne(const QByteArray &data, Locker &locker);

    const QByteArray m_id;
    const YubiKeyOath::Shared::Version m_application;
    const quint32 m_serialNumber;
};
