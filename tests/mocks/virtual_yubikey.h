/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "virtual_oath_device.h"

#include <QList>
#include <QString>

/**
 * @brief A YubiKey, of which only the OATH application is enabled at first
 *
 * What the other two applications answer follows yubikit 5.9.2 (management.py, yubiotp.py).
 */
class VirtualYubiKey : public VirtualOathDevice
{
public:
    /// @param id Eight bytes in hex: what SELECT tells about the key, and the salt of its password
    /// @param firmware What the OATH application says. That of a YubiKey NEO has a version of its own, below 3.
    explicit VirtualYubiKey(const QString &id,
                            const YubiKeyOath::Shared::Version &firmware = YubiKeyOath::Shared::Version(5, 4, 3));

    /// @param password Empty to remove it
    void setPassword(const QString &password);
    /// @return Whether this is the password of the key. An empty one stands for a key without a password.
    [[nodiscard]] bool hasPassword(const QString &password) const;

    /// Deletes all accounts and the password. The key then has another ID, as after "ykman oath reset".
    void resetOath(const QString &newId);

    /// Enables the Management application
    /// @param pages Fields that describe the key, without the length in front of each page
    void setManagementPages(const QList<QByteArray> &pages);
    /// Enables the OTP application
    /// @param serialNumber 0 if the owner of the key has forbidden it to tell the number
    void setOtp(const YubiKeyOath::Shared::Version &version, quint32 serialNumber);

protected:
    QByteArray execute(const Command &command) override;

private:
    enum class Application { None, Oath, Management, Otp };

    Answer answerTo(const Command &command, Locker &locker);
    [[nodiscard]] Answer answerOfManagement(const Command &command) const;
    [[nodiscard]] Answer answerOfOtp(const Command &command) const;
    Answer select(const QByteArray &application);
    Answer validate(const QByteArray &data);
    Answer setCode(const QByteArray &data);
    Answer put(const QByteArray &data);
    Answer remove(const QByteArray &data);
    Answer list() const;
    Answer calculateOne(const QByteArray &data, Locker &locker);
    Answer calculateAll(const QByteArray &data);

    [[nodiscard]] QByteArray passwordKey(const QString &password) const;

    QByteArray m_id;
    const YubiKeyOath::Shared::Version m_firmware;
    QByteArray m_passwordKey;
    QByteArray m_challenge;
    Application m_application = Application::None;
    QList<QByteArray> m_managementPages;
    std::optional<YubiKeyOath::Shared::Version> m_otpVersion;
    quint32 m_serialNumber = 0;
};
