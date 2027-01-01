/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import org.kde.kirigami as Kirigami

/// A field for a password that screen readers can tell from the others
Kirigami.PasswordField {
    required property string label

    Accessible.name: label
    Accessible.description: label  // Qt 6.12 does not give away the names of password fields
}
