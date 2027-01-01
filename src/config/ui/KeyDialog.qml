/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

/**
 * Dialog for one thing that the user does with a key. It stays open until the daemon has done it, and if that fails, the user
 * can try again.
 */
Kirigami.PromptDialog {
    id: dialog

    /// A KeyDelegate. Its type would make the files depend on each other in a circle.
    required property var key
    required property string actionText
    property alias actionIcon: action.icon.name
    /// Whether the user has entered everything
    property bool canStart: true
    /// The field to begin with, also after a failure
    property QQC2.TextField firstItem

    default property alias content: contentLayout.data

    /// The user wants to have it done
    signal started()

    function start() {
        action.trigger();
    }

    function focusFirstItem() {
        firstItem?.forceActiveFocus(Qt.TabFocusReason);
        firstItem?.selectAll();
    }

    // Kirigami finds the window with applicationWindow(), which modules for settings do not have
    parent: QQC2.Overlay.overlay
    focus: true
    standardButtons: Kirigami.Dialog.Cancel
    preferredWidth: Kirigami.Units.gridUnit * 22
    customFooterActions: Kirigami.Action {
        id: action
        enabled: dialog.canStart && !dialog.key.isBusy
        text: dialog.actionText
        onTriggered: dialog.started()
    }

    onOpened: focusFirstItem()
    onAboutToShow: key.devices.dismissProblem(key.path)
    onAboutToHide: {
        // The user has seen it here. A warning means that it is done, so it stays in the list.
        if (!key.isWarning) {
            key.devices.dismissProblem(key.path);
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Kirigami.Units.largeSpacing

        ColumnLayout {
            id: contentLayout
            Layout.fillWidth: true
            enabled: !dialog.key.isBusy
            spacing: Kirigami.Units.largeSpacing
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            // A warning comes with the end of the dialog, and appears in the list
            visible: dialog.key.problem.length > 0 && !dialog.key.isWarning
            type: Kirigami.MessageType.Error
            text: dialog.key.problem
        }

        QQC2.ProgressBar {
            Layout.fillWidth: true
            indeterminate: true
            visible: dialog.key.isBusy
        }
    }

    Connections {
        target: dialog.key.devices

        function onFinished(path: string, isDone: bool) {
            if (path !== dialog.key.path) {
                return;
            }
            if (isDone) {
                dialog.close();
            } else {
                dialog.focusFirstItem();
            }
        }
    }
}
