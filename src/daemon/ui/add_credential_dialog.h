/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDialog>
#include <QString>

#include <memory>

#include "types/oath_credential_data.h"
#include "shared/types/yubikey_value_types.h"

class QLineEdit;
class KPasswordLineEdit;
class QComboBox;
class QSpinBox;
class QCheckBox;
class QDialogButtonBox;
class QPushButton;
class QStandardItem;
class KMessageWidget;

namespace YubiKeyOath {
namespace Daemon {
using Shared::OathCredentialData;

class ProcessingOverlay;
class ScreenshotCapturer;

/// Asks for everything about a new account, or for the rest if a QR code or another program (AddCredential over D-Bus)
/// has told a part of it
class AddCredentialDialog : public QDialog
{
    Q_OBJECT

public:
    /// @param deviceId The device to begin with. The user can choose another one of @p devices.
    AddCredentialDialog(const OathCredentialData &initialData, const QList<Shared::DeviceInfo> &devices, const QString &deviceId);
    ~AddCredentialDialog() override;

    /// Closes the dialog, or shows why it has not worked
    void showSaveResult(bool success, const QString &errorMessage);

    /// Tells what the dialog is waiting for
    void updateOverlayStatus(const QString &message);

Q_SIGNALS:
    /// The data is valid. showSaveResult() has to follow.
    void credentialReadyToSave(const Shared::OathCredentialData &data, const QString &deviceId);

private:
    void setupUi();
    void onDeviceChanged(int index);
    void onOkClicked();
    void onScanQrClicked();
    void onCaptured(const QImage &screen);

    void updateFieldsForType();
    void fillFields(const OathCredentialData &credential);
    OathCredentialData getCredentialData() const;
    QString getSelectedDeviceId() const;
    /// Shows what is wrong with the input, if anything is
    bool validate();
    QStandardItem *algorithmItem(int index) const;
    void showMessage(const QString &text, int messageType);
    void showProcessingOverlay(const QString &message);
    void hideProcessingOverlay();
    void wipeSecretField();

    QWidget *m_form = nullptr;
    QLineEdit *m_issuerField = nullptr;
    QLineEdit *m_accountField = nullptr;
    KPasswordLineEdit *m_secretField = nullptr;
    QComboBox *m_typeCombo = nullptr;
    QComboBox *m_algorithmCombo = nullptr;
    QSpinBox *m_digitsSpinBox = nullptr;
    QSpinBox *m_periodSpinBox = nullptr;
    QSpinBox *m_counterSpinBox = nullptr;
    QCheckBox *m_touchCheckBox = nullptr;
    bool m_wantsTouch = false;  ///< also while a device is chosen that cannot wait for a touch
    QComboBox *m_deviceCombo = nullptr;
    QPushButton *m_scanQrButton = nullptr;
    QDialogButtonBox *m_buttonBox = nullptr;
    QPushButton *m_okButton = nullptr;
    KMessageWidget *m_messageWidget = nullptr;
    ProcessingOverlay *m_processingOverlay = nullptr;

    std::unique_ptr<ScreenshotCapturer> m_screenshot;  ///< The last one
    const QList<Shared::DeviceInfo> m_devices;         ///< The entries of m_deviceCombo
};

} // namespace Daemon
} // namespace YubiKeyOath
