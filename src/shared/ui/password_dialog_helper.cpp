/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "password_dialog_helper.h"
#include "password_dialog.h"
#include "logging_categories.h"
#include "../dbus/oath_manager_proxy.h"
#include "../dbus/oath_device_proxy.h"
#include "../dbus/oath_device_session_proxy.h"

#include <QMessageBox>
#include <QPointer>
#include <QtConcurrent/QtConcurrent>
#include <QFutureWatcher>
#include <KLocalizedString>
#include <utility>

namespace YubiKeyOath {
namespace Shared {
namespace PasswordDialogHelper {

void showDialog(
    const QString &deviceId,
    const QString &deviceName,
    const OathManagerProxy *manager,
    QObject *parent,
    const std::function<void()> &onPasswordSuccess)
{
    qCDebug(YubiKeyUILog) << "Showing password dialog for device:" << deviceId;

    // Create custom PasswordDialog
    auto *dlg = new PasswordDialog(deviceId, deviceName);

    // Auto-delete when closed
    dlg->setAttribute(Qt::WA_DeleteOnClose);

    // Connect device name changed signal - updates name immediately via device proxy
    QObject::connect(dlg, &PasswordDialog::deviceNameChanged, parent,
            [manager](const QString &devId, const QString &newName) {
                qCDebug(YubiKeyUILog) << "Device name changed to:" << newName;
                auto *device = manager->getDevice(devId);
                if (device) {
                    device->setName(newName);
                } else {
                    qCWarning(YubiKeyUILog) << "Device not found:" << devId;
                }
            });

    // Connect password entered signal
    // Note: Dialog already shows spinner before emitting this signal
    // Signal emits (deviceId, password), we ignore first param and use second
    QObject::connect(dlg, &PasswordDialog::passwordEntered, parent,
            [dlg, deviceId, manager, parent, onPasswordSuccess](const QString &devId, const QString &password) {
                // Use QPointer to safely check if dialog still exists
                const QPointer<PasswordDialog> dialogPtr(dlg);

                // Get device proxy
                const auto *device = manager->getDevice(devId);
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

                // Get session proxy for password operations
                auto *session = manager->getDeviceSession(devId);
                if (!session) {
                    qCWarning(YubiKeyUILog) << "Session proxy not found:" << devId;
                    if (dialogPtr) {
                        QMetaObject::invokeMethod(dialogPtr.data(), [dialogPtr] {
                            if (dialogPtr) {
                                dialogPtr->showError(i18n("Device session not found"));
                            }
                        }, Qt::QueuedConnection);
                    }
                    return;
                }

                // Run the blocking SavePassword D-Bus call OFF the GUI thread so the
                // KCM stays responsive to input during hardware verification (and a
                // possible touch wait) — TASK-032. The result is handled on the GUI
                // thread in the watcher's finished slot (lives on parent's thread).
                QFuture<std::pair<bool, QString>> const future = QtConcurrent::run([session, password] -> std::pair<bool, QString> {
                    QString errorMessage;
                    const bool ok = session->savePassword(password, errorMessage);
                    return {ok, errorMessage};
                });

                auto *watcher = new QFutureWatcher<std::pair<bool, QString>>(parent);
                QObject::connect(watcher, &QFutureWatcher<std::pair<bool, QString>>::finished, parent,
                        [watcher, dialogPtr, devId, onPasswordSuccess] {
                    watcher->deleteLater();
                    const auto [success, errorMessage] = watcher->result();
                    if (success) {
                        showWarning(errorMessage);  // also if the user has closed the dialog
                    }
                    if (!dialogPtr) {
                        qCDebug(YubiKeyUILog) << "Password dialog was closed before verification completed";
                        return;
                    }
                    if (success) {
                        qCDebug(YubiKeyUILog) << "Password saved successfully for device:" << devId;
                        // Device name is already updated via the deviceNameChanged signal.
                        dialogPtr->accept();
                        if (onPasswordSuccess) {
                            onPasswordSuccess();
                        }
                    } else {
                        qCWarning(YubiKeyUILog) << "Password test failed for device:" << devId;
                        dialogPtr->showError(errorMessage.isEmpty() ? i18n("Invalid password. Please try again.") : errorMessage);
                        // showError() calls setVerifying(false) internally
                    }
                });
                watcher->setFuture(future);
            });

    QObject::connect(dlg, &QDialog::rejected, parent,
            [] {
                qCDebug(YubiKeyUILog) << "Password dialog cancelled";
            });

    // Show non-modally and bring to front
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
}

void showWarning(const QString &text)
{
    if (text.isEmpty()) {
        return;
    }
    auto *const message = new QMessageBox(QMessageBox::Warning, i18n("YubiKey OATH"), text);
    message->setAttribute(Qt::WA_DeleteOnClose);
    message->show();
}

} // namespace PasswordDialogHelper
} // namespace Shared
} // namespace YubiKeyOath
