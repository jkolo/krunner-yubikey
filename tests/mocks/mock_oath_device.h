/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "daemon/oath/oath_device.h"
#include "types/oath_credential.h"
#include "shared/utils/version.h"
#include "shared/types/device_model.h"
#include <QObject>
#include <QString>
#include <QList>
#include <algorithm>
#include <optional>
#include <stop_token>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Mock implementation of OathDevice for testing
 *
 * Inherits from OathDevice to be compatible with services that expect OathDevice*.
 * Provides simplified mock implementations of all required virtual methods.
 */
class MockOathDevice : public OathDevice
{
    Q_OBJECT

public:
    explicit MockOathDevice(const QString &deviceId, QObject *parent = nullptr)
        : OathDevice(parent)
        , m_mockDeviceId(deviceId)
        , m_mockReaderName(QStringLiteral("Mock Reader"))
        , m_mockFirmwareVersion(5, 4, 2)
        , m_mockSerialNumber(0x12345678)
        , m_mockFormFactor(1)
    {
        // Initialize mock device model
        m_mockDeviceModel.brand = Shared::DeviceBrand::YubiKey;
        m_mockDeviceModel.modelCode = 0x05010803;  // YubiKey 5C NFC
        m_mockDeviceModel.modelString = QStringLiteral("YubiKey 5C NFC - Mock");
        m_mockDeviceModel.formFactor = 1;
    }

    ~MockOathDevice() override = default;

    // ========== OathDevice Pure Virtual Method Implementations ==========

    QString deviceId() const override { return m_mockDeviceId; }
    QString readerName() const override { return m_mockReaderName; }
    Shared::Version firmwareVersion() const override { return m_mockFirmwareVersion; }
    Shared::DeviceModel deviceModel() const override { return m_mockDeviceModel; }
    quint32 serialNumber() const override { return m_mockSerialNumber; }
    quint8 formFactor() const override { return m_mockFormFactor; }
    QList<Shared::OathCredential> credentials() const override { return m_mockCredentials; }

    // ========== OATH Operations ==========

    OathResult<Shared::GenerateCodeResult> generateCode(const QString &) override { return m_codeResult; }

    OathResult<void> addCredential(const Shared::OathCredentialData &, IfExists, const std::stop_token &) override
    {
        return m_addResult;
    }

    OathResult<void> deleteCredential(const QString &) override { return m_deleteResult; }

    OathResult<void> authenticateWithPassword(const QString &password) override
    {
        if (!requiresPassword() || password == m_correctPassword) {
            return {};
        }
        return std::unexpected(OathError{.kind = OathError::Kind::WrongPassword});
    }

    OathResult<void> changePassword(const QString &oldPassword, const QString &newPassword) override
    {
        return authenticateWithPassword(oldPassword).transform([this, &newPassword] {
            m_correctPassword = newPassword;
            setRequiresPassword(!newPassword.isEmpty());
        });
    }

    void updateCredentialCacheAsync() override {}

    // ========== Test Helper Methods ==========

    /**
     * @brief Sets what the key tells about itself
     * @param serialNumber 0 if the key does not tell it
     */
    void setModel(const Shared::DeviceModel &model, quint32 serialNumber)
    {
        m_mockDeviceModel = model;
        m_mockSerialNumber = serialNumber;
    }

    /// Without this, the credentials of the key have not been read yet
    void setCredentials(const QList<Shared::OathCredential> &credentials)
    {
        m_mockCredentials = credentials;
        m_hasReadCredentials = true;
    }

    void setCodeResult(OathResult<Shared::GenerateCodeResult> result) { m_codeResult = std::move(result); }
    void setAddResult(OathResult<void> result) { m_addResult = result; }
    void setDeleteResult(OathResult<void> result) { m_deleteResult = result; }
    void setCorrectPassword(const QString &password) { m_correctPassword = password; }

    void setRequiresPassword(bool required)
    {
        setPasswordState(required ? PasswordState::Known : PasswordState::NotNeeded);
    }

private:
    // Mock device information (to override base class pure virtuals)
    QString m_mockDeviceId;
    QString m_mockReaderName;
    Shared::Version m_mockFirmwareVersion;
    Shared::DeviceModel m_mockDeviceModel;
    quint32 m_mockSerialNumber;
    quint8 m_mockFormFactor;
    QList<Shared::OathCredential> m_mockCredentials;
    QString m_correctPassword;

    OathResult<Shared::GenerateCodeResult> m_codeResult;
    OathResult<void> m_addResult;
    OathResult<void> m_deleteResult;
};

} // namespace Daemon
} // namespace YubiKeyOath
