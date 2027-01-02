/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "add_credential_dialog.h"
#include "processing_overlay.h"
#include "../utils/screenshot_capturer.h"
#include "../utils/qr_code_parser.h"
#include "../utils/otpauth_uri_parser.h"
#include "../logging_categories.h"
#include <QVBoxLayout>
#include <QFormLayout>
#include <QLineEdit>
#include <QComboBox>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QCheckBox>
#include <QPushButton>
#include <QDialogButtonBox>
#include <KMessageWidget>
#include <KPasswordLineEdit>
#include <QtConcurrent/QtConcurrent>
#include <QIcon>
#include <KLocalizedString>

#include <limits>

namespace YubiKeyOath {
namespace Daemon {
using Shared::OathCredentialData;
using Shared::OathAlgorithm;
using Shared::OathType;

AddCredentialDialog::AddCredentialDialog(const OathCredentialData &initialData, const QList<Shared::DeviceInfo> &devices,
                                         const QString &deviceId)
    : m_wantsTouch(initialData.requireTouch)
    , m_devices(devices)
{
    setWindowTitle(i18n("Add OATH Credential"));
    setMinimumWidth(500);
    setupUi();
    fillFields(initialData);
    if (const int index = m_deviceCombo->findData(deviceId); index >= 0) {
        m_deviceCombo->setCurrentIndex(index);
    }
}

void AddCredentialDialog::setupUi()
{
    auto *const mainLayout = new QVBoxLayout(this);

    m_messageWidget = new KMessageWidget(this);
    m_messageWidget->setCloseButtonVisible(true);
    m_messageWidget->setWordWrap(true);
    m_messageWidget->hide();
    mainLayout->addWidget(m_messageWidget);

    m_scanQrButton = new QPushButton(QIcon::fromTheme(QStringLiteral("scanner")), i18n("Scan QR Code from Screen"), this);
    m_scanQrButton->setToolTip(i18n("Capture screenshot and scan QR code"));
    connect(m_scanQrButton, &QPushButton::clicked, this, &AddCredentialDialog::onScanQrClicked);
    mainLayout->addWidget(m_scanQrButton);

    m_form = new QWidget(this);
    auto *const formLayout = new QFormLayout(m_form);
    formLayout->setContentsMargins({});
    formLayout->setSpacing(12);
    mainLayout->addWidget(m_form);

    m_issuerField = new QLineEdit(this);
    m_issuerField->setPlaceholderText(i18n("e.g., Google, GitHub"));
    formLayout->addRow(i18n("Issuer:"), m_issuerField);

    m_accountField = new QLineEdit(this);
    m_accountField->setPlaceholderText(i18n("e.g., user@example.com"));
    formLayout->addRow(i18n("Account:"), m_accountField);

    m_secretField = new KPasswordLineEdit(this);
    m_secretField->setRevealPasswordMode(KPassword::RevealMode::Always);  // also for a secret from a QR code
    m_secretField->lineEdit()->setPlaceholderText(i18n("Base32 encoded secret"));
    formLayout->addRow(i18n("Secret:"), m_secretField);

    m_typeCombo = new QComboBox(this);
    m_typeCombo->addItem(i18n("TOTP (Time-based)"), QVariant::fromValue(OathType::TOTP));
    m_typeCombo->addItem(i18n("HOTP (Counter-based)"), QVariant::fromValue(OathType::HOTP));
    connect(m_typeCombo, &QComboBox::currentIndexChanged, this, &AddCredentialDialog::updateFieldsForType);
    formLayout->addRow(i18n("Type:"), m_typeCombo);

    m_algorithmCombo = new QComboBox(this);
    m_algorithmCombo->addItem(QStringLiteral("SHA1"), QVariant::fromValue(OathAlgorithm::SHA1));
    m_algorithmCombo->addItem(QStringLiteral("SHA256"), QVariant::fromValue(OathAlgorithm::SHA256));
    m_algorithmCombo->addItem(QStringLiteral("SHA512"), QVariant::fromValue(OathAlgorithm::SHA512));
    formLayout->addRow(i18n("Algorithm:"), m_algorithmCombo);

    m_digitsSpinBox = new QSpinBox(this);
    m_digitsSpinBox->setRange(6, 8);
    formLayout->addRow(i18n("Digits:"), m_digitsSpinBox);

    m_periodSpinBox = new QSpinBox(this);
    m_periodSpinBox->setRange(1, std::numeric_limits<int>::max());
    m_periodSpinBox->setSuffix(i18n(" seconds"));
    formLayout->addRow(i18n("Period:"), m_periodSpinBox);

    m_counterSpinBox = new QSpinBox(this);
    m_counterSpinBox->setRange(0, std::numeric_limits<int>::max());
    formLayout->addRow(i18n("Initial Counter:"), m_counterSpinBox);

    m_touchCheckBox = new QCheckBox(i18n("Require physical touch to generate code"), this);
    m_touchCheckBox->setChecked(m_wantsTouch);
    connect(m_touchCheckBox, &QCheckBox::clicked, this, [this](bool checked) { m_wantsTouch = checked; });
    formLayout->addRow(QString(), m_touchCheckBox);

    m_deviceCombo = new QComboBox(this);
    if (m_devices.isEmpty()) {
        m_deviceCombo->addItem(i18n("No devices available"));
        m_deviceCombo->setEnabled(false);
    } else {
        for (const Shared::DeviceInfo &device : m_devices) {
            m_deviceCombo->addItem(device.deviceName, device.deviceId);
        }
        connect(m_deviceCombo, &QComboBox::currentIndexChanged, this, &AddCredentialDialog::onDeviceChanged);
        onDeviceChanged(0);
    }
    formLayout->addRow(i18n("Target Device:"), m_deviceCombo);

    m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_okButton = m_buttonBox->button(QDialogButtonBox::Ok);
    m_okButton->setText(i18nc("@action:button adds an account to a key", "Add"));
    m_okButton->setDefault(true);
    connect(m_buttonBox, &QDialogButtonBox::accepted, this, &AddCredentialDialog::onOkClicked);
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(m_buttonBox);

    m_processingOverlay = new ProcessingOverlay(this);
    updateFieldsForType();
}

void AddCredentialDialog::onDeviceChanged(int index)
{
    const Shared::DeviceInfo &device = m_devices.at(index);
    const auto explain = [](bool isSupported) {
        return isSupported ? QString() : i18n("The device does not support this");
    };

    const bool canWaitForTouch = device.model.supportsTouch(device.firmwareVersion);
    m_touchCheckBox->setEnabled(canWaitForTouch);
    m_touchCheckBox->setToolTip(explain(canWaitForTouch));
    m_touchCheckBox->setChecked(canWaitForTouch && m_wantsTouch);

    const bool canUseSha512 = device.model.supportsSha512(device.firmwareVersion);
    QStandardItem *const sha512 = algorithmItem(m_algorithmCombo->findData(QVariant::fromValue(OathAlgorithm::SHA512)));
    sha512->setEnabled(canUseSha512);
    sha512->setToolTip(explain(canUseSha512));
}

QStandardItem *AddCredentialDialog::algorithmItem(int index) const
{
    return qobject_cast<QStandardItemModel *>(m_algorithmCombo->model())->item(index);
}

void AddCredentialDialog::updateFieldsForType()
{
    const bool isTotp = m_typeCombo->currentData().value<OathType>() == OathType::TOTP;
    auto *const formLayout = qobject_cast<QFormLayout *>(m_form->layout());
    formLayout->setRowVisible(m_periodSpinBox, isTotp);
    formLayout->setRowVisible(m_counterSpinBox, !isTotp);
}

void AddCredentialDialog::onOkClicked()
{
    if (validate()) {
        showProcessingOverlay(i18n("Saving credential"));
        Q_EMIT credentialReadyToSave(getCredentialData(), getSelectedDeviceId());
    }
}

bool AddCredentialDialog::validate()
{
    const auto complain = [this](const QString &problem, QWidget *field = nullptr) {
        showMessage(problem, KMessageWidget::Error);
        if (field) {
            field->setFocus();
        }
        return false;
    };

    if (m_issuerField->text().trimmed().isEmpty()) {
        return complain(i18n("Issuer is required"), m_issuerField);
    }
    if (m_accountField->text().trimmed().isEmpty()) {
        return complain(i18n("Account is required"), m_accountField);
    }
    if (m_secretField->password().trimmed().isEmpty()) {
        return complain(i18n("Secret is required"), m_secretField);
    }
    // Nobody can choose such an algorithm, but a QR code can. With another one, the codes would be wrong.
    if (!algorithmItem(m_algorithmCombo->currentIndex())->isEnabled()) {
        return complain(i18n("The device cannot calculate codes with %1", m_algorithmCombo->currentText()));
    }
    if (const QString problem = getCredentialData().validate(); !problem.isEmpty()) {
        return complain(problem);
    }
    if (getSelectedDeviceId().isEmpty()) {
        return complain(i18n("No devices available"));
    }
    return true;
}

OathCredentialData AddCredentialDialog::getCredentialData() const
{
    OathCredentialData credential;
    credential.issuer = m_issuerField->text().trimmed();
    credential.account = m_accountField->text().trimmed();
    credential.name = credential.issuer + QStringLiteral(":") + credential.account;
    credential.secret = m_secretField->password().trimmed();
    credential.type = m_typeCombo->currentData().value<OathType>();
    credential.algorithm = m_algorithmCombo->currentData().value<OathAlgorithm>();
    credential.digits = m_digitsSpinBox->value();
    credential.period = m_periodSpinBox->value();
    credential.counter = static_cast<quint32>(m_counterSpinBox->value());
    credential.requireTouch = m_touchCheckBox->isChecked();
    return credential;
}

QString AddCredentialDialog::getSelectedDeviceId() const
{
    return m_deviceCombo->currentData().toString();  // the "No devices available" item has no data
}

void AddCredentialDialog::onScanQrClicked()
{
    showProcessingOverlay(i18n("Scanning screen"));
    m_screenshot = std::make_unique<ScreenshotCapturer>();
    connect(m_screenshot.get(), &ScreenshotCapturer::captured, this, &AddCredentialDialog::onCaptured);
    m_screenshot->capture();
}

void AddCredentialDialog::fillFields(const OathCredentialData &credential)
{
    m_issuerField->setText(credential.issuer);
    m_accountField->setText(credential.account);
    m_secretField->setPassword(credential.secret);
    m_typeCombo->setCurrentIndex(m_typeCombo->findData(QVariant::fromValue(credential.type)));
    m_algorithmCombo->setCurrentIndex(m_algorithmCombo->findData(QVariant::fromValue(credential.algorithm)));
    m_digitsSpinBox->setValue(credential.digits);
    m_periodSpinBox->setValue(credential.period);
    m_counterSpinBox->setValue(static_cast<int>(credential.counter));
}

void AddCredentialDialog::showProcessingOverlay(const QString &message)
{
    m_messageWidget->hide();  // It is about something that the user has done before
    m_processingOverlay->show(message);

    // The overlay only keeps the mouse away. Without this, the keyboard could submit a second time
    // or change fields that have been read already. Cancel has to stay within reach, so the buttons
    // go on top.
    m_processingOverlay->setFocus();
    m_scanQrButton->setEnabled(false);
    m_form->setEnabled(false);
    m_okButton->setEnabled(false);
    m_buttonBox->raise();
}

void AddCredentialDialog::onCaptured(const QImage &screen)
{
    if (screen.isNull()) {
        hideProcessingOverlay();
        showMessage(i18n("Screenshot capture failed. Please ensure:\n"
                         "• KDE/KWin compositor is running\n"
                         "• No other screenshot tools are active\n"
                         "• Daemon has proper D-Bus permissions"),
                    KMessageWidget::Error);
        return;
    }

    updateOverlayStatus(i18n("Processing QR code"));
    using ScannedCredential = std::expected<OathCredentialData, QString>;
    QtConcurrent::run([screen] -> ScannedCredential {
        const std::optional<QString> uri = QrCodeParser::parse(screen);
        if (!uri) {
            return std::unexpected(i18n("No QR code found in the screenshot. Please try again."));
        }
        return OtpauthUriParser::parse(*uri);
    }).then(this, [this](const ScannedCredential &credential) {
        hideProcessingOverlay();
        if (!credential) {
            qCWarning(OathDaemonLog) << "AddCredentialDialog: QR processing failed:" << credential.error();
            showMessage(credential.error(), KMessageWidget::Error);
            return;
        }
        fillFields(*credential);
        showMessage(i18n("QR code scanned successfully. Please review the information below."), KMessageWidget::Positive);
    });
}

void AddCredentialDialog::hideProcessingOverlay()
{
    m_processingOverlay->finish();
    m_scanQrButton->setEnabled(true);
    m_form->setEnabled(true);
    m_okButton->setEnabled(true);
    m_issuerField->setFocus();
}

void AddCredentialDialog::updateOverlayStatus(const QString &message)
{
    m_processingOverlay->updateStatus(message);
}

void AddCredentialDialog::showMessage(const QString &text, int messageType)
{
    m_messageWidget->setText(text);
    m_messageWidget->setMessageType(static_cast<KMessageWidget::MessageType>(messageType));
    m_messageWidget->animatedShow();
}

void AddCredentialDialog::showSaveResult(bool success, const QString &errorMessage)
{
    hideProcessingOverlay();
    if (success) {
        wipeSecretField();
        accept();
    } else {
        qCWarning(OathDaemonLog) << "AddCredentialDialog: Could not save the account:" << errorMessage;
        showMessage(errorMessage, KMessageWidget::Error);
    }
}

AddCredentialDialog::~AddCredentialDialog()
{
    wipeSecretField();
}

void AddCredentialDialog::wipeSecretField()
{
    // Overwritten first, so that less of it stays in memory. That does not reach the copies that Qt makes of it.
    m_secretField->setPassword(QString(m_secretField->password().length(), QLatin1Char('0')));
    m_secretField->clear();
}

} // namespace Daemon
} // namespace YubiKeyOath
