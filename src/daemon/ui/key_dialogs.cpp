/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "key_dialogs.h"

#include "actions/notifier.h"
#include "add_credential_dialog.h"
#include "error_text.h"
#include "infrastructure/pcsc_worker_pool.h"
#include "oath/oath_device.h"
#include "oath/oath_device_manager.h"
#include "password_dialog.h"
#include "services/credential_service.h"
#include "services/password_service.h"
#include "storage/oath_database.h"
#include "utils/device_name_formatter.h"

#include <KLocalizedString>
#include <KMessageDialog>
#include <KStandardGuiItem>
#include <KWindowSystem>

#include <QIcon>

#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

KeyDialogs::KeyDialogs(const ActionTools &tools, PasswordService &passwords)
    : m_tools(tools)
    , m_passwords(passwords)
{
}

KeyDialogs::~KeyDialogs()
{
    for (const auto &[question, dialog] : std::exchange(m_dialogs, {})) {
        delete dialog;
    }
}

bool KeyDialogs::raise(const Question &question, const QString &activationToken)
{
    const auto dialog = m_dialogs.find(question);
    if (dialog == m_dialogs.end()) {
        return false;
    }
    KWindowSystem::setCurrentXdgActivationToken(activationToken);
    KWindowSystem::activateWindow(dialog->second->windowHandle());
    return true;
}

void KeyDialogs::open(const Question &question, QDialog *dialog, const QString &activationToken)
{
    m_dialogs.emplace(question, dialog);
    connect(dialog, &QDialog::finished, this, [this, question] { m_dialogs.erase(question); });
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowIcon(QIcon::fromTheme(QStringLiteral("yubikey-oath")));
    dialog->show();
    raise(question, activationToken);
}

void KeyDialogs::addAccount(const QString &keyId, const OathCredentialData &account, const QString &activationToken)
{
    const Question question(Kind::Adding, keyId, QString());
    if (raise(question, activationToken)) {
        return;
    }
    QList<DeviceInfo> keys;
    const QList<OathDatabase::DeviceRecord> records = m_tools.database->getAllDevices();
    for (const OathDatabase::DeviceRecord &record : records) {
        keys << describe(record.deviceId);
    }
    auto *const dialog = new AddCredentialDialog(account, keys, keyId);

    std::stop_source closing;
    connect(dialog, &AddCredentialDialog::credentialReadyToSave, this,
            [this, dialog, closed = closing.get_token()](const OathCredentialData &data, const QString &chosenKeyId) {
        save(dialog, data, chosenKeyId, closed);
    });
    connect(dialog, &QDialog::rejected, this, [closing = std::move(closing)] mutable { closing.request_stop(); });
    open(question, dialog, activationToken);
}

void KeyDialogs::save(const QPointer<AddCredentialDialog> &dialog, const OathCredentialData &account, const QString &keyId,
                      const std::stop_token &closed)
{
    const OathDevice *const key = m_tools.devices->getDevice(keyId);
    if (!key || key->state() < DeviceState::Ready) {
        dialog->updateOverlayStatus(i18n("Waiting for device connection"));
        // A key that has just been plugged in is not ready, because its password is not known yet
        connect(m_tools.devices, &OathDeviceManager::credentialCacheFetchedForDevice, dialog, [this, dialog, account, keyId, closed] {
            save(dialog, account, keyId, closed);
        }, Qt::SingleShotConnection);
        return;
    }

    const bool needsTouch = account.requireTouch && key->deviceModel().needsTouchToAdd();
    dialog->updateOverlayStatus(needsTouch ? i18n("Touch the device to save the credential") : i18n("Saving credential"));
    m_tools.credentials->addCredential(keyId, account, OathDevice::IfExists::Refuse, closed)
        .then(this, [this, dialog, name = account.name](const OathResult<QString> &added) {
            if (added) {
                // Also if the window was closed during the write, when it was too late to cancel
                m_tools.notifier->showInfo(i18n("Credential Added"), i18n("Credential '%1' has been added successfully", name));
            }
            if (dialog) {
                dialog->showSaveResult(added.has_value(), added ? QString() : errorText(added.error()));
            }
        });
}

void KeyDialogs::askForPassword(const QString &keyId, const QString &activationToken)
{
    const Question question(Kind::Password, keyId, QString());
    if (raise(question, activationToken)) {
        return;
    }
    const DeviceInfo key = describe(keyId);
    auto *const dialog = new PasswordDialog(key.deviceName);
    dialog->setIcon(QIcon::fromTheme(key.model.iconName()));
    connect(dialog, &PasswordDialog::entered, this, [this, dialog, keyId](const QString &password) { tryPassword(dialog, keyId, password); });
    open(question, dialog, activationToken);
}

void KeyDialogs::tryPassword(const QPointer<PasswordDialog> &dialog, const QString &keyId, const QString &password)
{
    PcscWorkerPool::instance().submit(keyId, [this, dialog, keyId, password] {
        const OathResult<void> saved = m_passwords.savePassword(keyId, password);
        QMetaObject::invokeMethod(this, [this, dialog, keyId, saved] {
            const bool isAccepted = saved || saved.error().kind == OathError::Kind::PasswordNotSaved;
            if (isAccepted && !saved) {
                m_tools.notifier->showProblem(describe(keyId).deviceName, errorText(saved.error()));
            }
            if (dialog) {
                dialog->showResult(isAccepted ? OathResult<void>() : saved);
            }
        }, Qt::QueuedConnection);
    }, PcscOperationPriority::UserInteraction);
}

void KeyDialogs::askToDelete(const QString &keyId, const QString &accountName, const QString &activationToken)
{
    const Question question(Kind::Deletion, keyId, accountName);
    if (raise(question, activationToken)) {
        return;
    }
    const DeviceInfo key = describe(keyId);
    QString text = i18n("<p>Delete '%1' from '%2'?</p><p>This action cannot be undone.</p>", accountName.toHtmlEscaped(),
                        key.deviceName.toHtmlEscaped());
    if (key.model.needsTouchToDelete(key.firmwareVersion)) {
        text += i18n("<p>Then touch the device to confirm.</p>");
    }
    auto *const dialog = new KMessageDialog(KMessageDialog::WarningContinueCancel, text);
    dialog->setCaption(i18n("Delete Credential?"));
    dialog->setIcon({});  // the one for a warning
    dialog->setButtons(KStandardGuiItem::del(), {}, KStandardGuiItem::cancel());
    connect(dialog, &QDialog::finished, this, [this, keyId, accountName](int answer) {
        if (answer != KMessageDialog::PrimaryAction) {
            return;
        }
        m_tools.credentials->deleteCredential(keyId, accountName).then(this, [this, accountName](const OathResult<void> &deleted) {
            if (!deleted) {
                m_tools.notifier->showProblem(accountName, errorText(deleted.error()));
            }
        });
    });
    open(question, dialog, activationToken);
}

DeviceInfo KeyDialogs::describe(const QString &keyId) const
{
    DeviceInfo key;
    key._internalDeviceId = keyId;
    key.deviceName = DeviceNameFormatter::getDeviceDisplayName(keyId, m_tools.database);
    if (const std::optional<OathDatabase::DeviceRecord> record = m_tools.database->getDevice(keyId)) {
        key.model = DeviceModel(record->deviceModel);
        key.firmwareVersion = record->firmwareVersion;
    }
    return key;
}

} // namespace Daemon
} // namespace YubiKeyOath
