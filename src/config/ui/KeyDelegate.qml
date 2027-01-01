/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.ki18n
import org.kde.kirigami as Kirigami
import org.kde.kirigami.delegates as KD

/// One key with everything that the user can do with it
ColumnLayout {
    id: delegate

    required property var devices

    required property string path
    required property string name
    required property string iconName
    required property string status
    required property bool isConnected
    required property bool needsPassword
    required property bool hasPassword
    required property bool canChangePassword
    required property bool isBusy
    required property string problem
    required property bool isWarning

    readonly property bool canChange: !isBusy && !devices.isOutdated

    /// The control with the focus may be gone or disabled now
    signal controlsChanged()

    function checkControls() {
        if (!dialog.active) {  // or else the focus is there, and comes back when the dialog has closed
            controlsChanged();
        }
    }

    onCanChangeChanged: checkControls()
    onNeedsPasswordChanged: checkControls()
    onCanChangePasswordChanged: checkControls()

    Accessible.role: Accessible.ListItem
    Accessible.name: name
    Accessible.description: status

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    RowLayout {
        spacing: Kirigami.Units.smallSpacing

        KD.IconTitleSubtitleWithActions {
            Layout.fillWidth: true

            icon.name: delegate.iconName
            icon.width: Kirigami.Units.iconSizes.large
            icon.height: Kirigami.Units.iconSizes.large
            opacity: delegate.isConnected ? 1 : 0.7
            title: delegate.name
            subtitle: delegate.status
            textFormat: Text.PlainText

            actions: [
                Kirigami.Action {
                    visible: delegate.needsPassword
                    enabled: delegate.canChange
                    icon.name: "unlock-symbolic"
                    text: texts.i18n("Enter Password…")
                    onTriggered: dialog.open(passwordDialog)
                },
                Kirigami.Action {
                    displayHint: Kirigami.DisplayHint.IconOnly
                    enabled: delegate.canChange
                    icon.name: "edit-rename-symbolic"
                    text: texts.i18n("Rename…")
                    onTriggered: dialog.open(nameDialog)
                },
                Kirigami.Action {
                    displayHint: Kirigami.DisplayHint.IconOnly
                    visible: delegate.canChangePassword
                    enabled: delegate.canChange
                    icon.name: "lock-symbolic"
                    text: delegate.hasPassword ? texts.i18n("Change Password…") : texts.i18n("Set Password…")
                    onTriggered: dialog.open(changePasswordDialog)
                },
                Kirigami.Action {
                    displayHint: Kirigami.DisplayHint.IconOnly
                    enabled: delegate.canChange
                    icon.name: "edit-delete-remove-symbolic"
                    text: texts.i18n("Forget…")
                    onTriggered: dialog.open(forgetDialog)
                }
            ]
        }

        QQC2.BusyIndicator {
            running: delegate.isBusy
            visible: running
            Accessible.name: texts.i18n("Waiting for the key")
        }
    }

    Kirigami.InlineMessage {
        Layout.fillWidth: true

        visible: delegate.problem.length > 0 && !dialog.active
        type: delegate.isWarning ? Kirigami.MessageType.Warning : Kirigami.MessageType.Error
        text: delegate.problem
        // showCloseButton would only hide the message until the next one comes
        actions: Kirigami.Action {
            displayHint: Kirigami.DisplayHint.IconOnly
            icon.name: "dialog-close-symbolic"
            text: texts.i18n("Close")
            onTriggered: delegate.devices.dismissProblem(delegate.path)
        }
    }

    Loader {
        id: dialog

        function open(component: Component) {
            active = false;  // The last one may still be closing
            sourceComponent = component;
            active = true;
        }

        active: false
        visible: false
        onLoaded: (item as KeyDialog).open()
    }

    Connections {
        target: dialog.item

        function onClosed() {
            dialog.active = false;
            delegate.checkControls();
        }
    }

    Component {
        id: passwordDialog

        PasswordDialog {
            key: delegate
        }
    }

    Component {
        id: nameDialog

        NameDialog {
            key: delegate
        }
    }

    Component {
        id: changePasswordDialog

        ChangePasswordDialog {
            key: delegate
        }
    }

    Component {
        id: forgetDialog

        ForgetDialog {
            key: delegate
        }
    }
}
