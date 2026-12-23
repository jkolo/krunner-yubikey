/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "change_password_dialog_helper.h"
#include "change_password_dialog.h"
#include "logging_categories.h"
#include "password_dialog_helper.h"
#include "../dbus/oath_manager_proxy.h"
#include "../dbus/oath_device_proxy.h"

#include <QPointer>
#include <QtConcurrent/QtConcurrent>
#include <QFutureWatcher>
#include <KLocalizedString>
#include <utility>

namespace YubiKeyOath {
namespace Shared {
namespace ChangePasswordDialogHelper {

void showDialog(
    const QString &deviceId,
    const QString &deviceName,
    bool requiresPassword,
    const OathManagerProxy *manager,
    QObject *parent,
    const std::function<void()> &onPasswordChangeSuccess)
{
    qCDebug(YubiKeyUILog) << "Showing change password dialog for device:" << deviceId
                          << "requiresPassword:" << requiresPassword;

    // Create change password dialog
    auto *dlg = new ChangePasswordDialog(deviceId, deviceName, requiresPassword);

    // Auto-delete when closed
    dlg->setAttribute(Qt::WA_DeleteOnClose);

    // Connect password change requested signal
    QObject::connect(dlg, &ChangePasswordDialog::passwordChangeRequested, parent,
            [dlg, deviceId, manager, parent, onPasswordChangeSuccess](
                const QString &devId,
                const QString &oldPassword,
                const QString &newPassword) {
                // Use QPointer to safely check if dialog still exists
                const QPointer<ChangePasswordDialog> dialogPtr(dlg);

                // Get device proxy
                OathDeviceProxy *device = manager->getDevice(devId);
                if (!device) {
                    qCWarning(YubiKeyUILog) << "Device not found:" << devId;
                    if (dialogPtr) {
                        QMetaObject::invokeMethod(dialogPtr.data(), [dialogPtr] {
                            if (dialogPtr) {
                                dialogPtr->showError(i18n("Device not found"));
                            }
                        }, Qt::QueuedConnection);
                    }
                    return;
                }

                // Run the blocking ChangePassword D-Bus call OFF the GUI thread so the
                // KCM stays responsive during hardware verification / touch (TASK-032).
                // The detailed error message is carried back with the bool result.
                QFuture<std::pair<bool, QString>> const future =
                    QtConcurrent::run([device, oldPassword, newPassword] -> std::pair<bool, QString> {
                        QString err;
                        const bool ok = device->changePassword(oldPassword, newPassword, err);
                        return {ok, err};
                    });

                auto *watcher = new QFutureWatcher<std::pair<bool, QString>>(parent);
                QObject::connect(watcher, &QFutureWatcher<std::pair<bool, QString>>::finished, parent,
                        [watcher, dialogPtr, devId, newPassword, onPasswordChangeSuccess] {
                    watcher->deleteLater();
                    const auto [success, errorMessage] = watcher->result();
                    if (success) {
                        PasswordDialogHelper::showWarning(errorMessage);  // also if the user has closed the dialog
                    }
                    if (!dialogPtr) {
                        qCDebug(YubiKeyUILog) << "Change password dialog was closed before operation completed";
                        return;
                    }
                    if (success) {
                        qCDebug(YubiKeyUILog) << (newPassword.isEmpty()
                            ? "Password removed successfully for device:"
                            : "Password changed successfully for device:") << devId;
                        dialogPtr->accept();
                        if (onPasswordChangeSuccess) {
                            onPasswordChangeSuccess();
                        }
                    } else {
                        qCWarning(YubiKeyUILog) << "Password change failed for device:" << devId << "Error:" << errorMessage;
                        const QString displayError = errorMessage.isEmpty()
                            ? i18n("Failed to change password.\n"
                                   "The current password may be incorrect, or the YubiKey may not be accessible.")
                            : errorMessage;
                        dialogPtr->showError(displayError);
                    }
                });
                watcher->setFuture(future);
            });

    // Show dialog (non-modal)
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
}

} // namespace ChangePasswordDialogHelper
} // namespace Shared
} // namespace YubiKeyOath
