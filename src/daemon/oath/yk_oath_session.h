/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <atomic>
#include <optional>
#include <QByteArray>
#include <QElapsedTimer>
#include <QString>
#include <QList>
#include "types/oath_credential.h"
#include "types/oath_credential_data.h"
#include "types/yubikey_value_types.h"
#include "oath_protocol.h"
#include "management_protocol.h"
#include "common/result.h"
#include "shared/types/yubikey_model.h"
#include "shared/utils/version.h"
#include "../pcsc/i_oath_selector.h"

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

class CardConnection;

/**
 * @brief Extended device information from Management/PIV APIs
 */
struct ExtendedDeviceInfo {
    Version firmwareVersion;    ///< Firmware version
    YubiKeyModel model{0};      ///< Device model (0xSSVVPPFF)
    YubiKeyModel deviceModel{0}; ///< Alias for model (for compatibility)
    quint32 serialNumber{0};    ///< Device serial number
    quint8 formFactor{0};       ///< Form factor code
};

/**
 * @brief Exchanges OATH commands and answers with a key
 *
 * Works as it is for a YubiKey. NitrokeyOathSession adapts it to a Nitrokey.
 *
 * Does not own the CardConnection. NOT thread-safe: the caller must take care that only one thread at a
 * time uses it. All methods wait for the key.
 */
class YkOathSession : public IOathSelector
{
public:
    /**
     * @brief Constructs OATH session for YubiKey device
     * @param card Connection to the card. It must outlive the session.
     * @param deviceId Device ID (hex string) for logging/debugging
     */
    YkOathSession(CardConnection &card, QString deviceId);
    ~YkOathSession() override;

    // OATH protocol operations (virtual methods can be overridden in subclasses)
    Result<void> selectOathApplication(QByteArray &outChallenge, Version &outFirmwareVersion) override;
    virtual Result<GenerateCodeResult> calculateCode(const OathCredential &credential);
    virtual Result<QList<OathCredential>> calculateAll();
    /// @return The names of everything on the key, also of entries that give no codes
    virtual Result<QStringList> storedNames();
    virtual Result<void> authenticate(const QString &password, const QString &deviceId);
    virtual Result<void> putCredential(const OathCredentialData &data);
    virtual Result<void> deleteCredential(const QString &name);
    virtual Result<void> setPassword(const QString &newPassword, const QString &deviceId);
    virtual Result<void> removePassword();
    virtual Result<void> changePassword(const QString &oldPassword,
                                const QString &newPassword,
                                const QString &deviceId);
    virtual Result<ExtendedDeviceInfo> getExtendedDeviceInfo(const QString &readerName = QString());
    [[nodiscard]] virtual QString deviceId() const { return m_deviceId; }
    [[nodiscard]] virtual bool requiresPassword() const { return m_requiresPassword; }
    [[nodiscard]] virtual quint32 selectSerialNumber() const { return m_selectSerialNumber; }

    /// Some readers need a pause between two commands
    void setRateLimitMs(qint64 intervalMs);

protected:
    /// How the brands differ in the commands that both know
    struct Dialect {
        quint8 nextPartInstruction;   ///< asks for the next part of a long answer
        bool calculateExpectsData;    ///< see CommandApdu::expectsData
    };

    YkOathSession(CardConnection &card, QString deviceId, const Dialect &dialect);

    /// Sends a command and collects all parts of the answer
    /// @return Nothing if a part of it is missing
    std::optional<ResponseApdu> send(const CommandApdu &command);

    CardConnection &m_card;
    QString m_deviceId;        ///< Device ID from SELECT response
    Version m_firmwareVersion;  ///< Firmware version from SELECT TAG_VERSION
    quint32 m_selectSerialNumber = 0;  ///< Serial number from SELECT TAG_SERIAL_NUMBER (0x8F), strategy #0
    bool m_requiresPassword = false;  ///< Password requirement from SELECT TAG_CHALLENGE presence
    const Dialect m_dialect;
    QElapsedTimer m_sinceLastCommand;
    std::atomic<qint64> m_rateLimitMs = 0;  ///< Another thread can change it.
};

} // namespace Daemon
} // namespace YubiKeyOath
