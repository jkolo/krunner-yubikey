/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "daemon/input/modifier_keys.h"

/// The keyboard of a user who holds the keys that the test wants
class FakeModifierKeys : public YubiKeyOath::Daemon::ModifierKeys
{
    Q_OBJECT

public:
    [[nodiscard]] QList<Qt::Key> pressed() const override { return m_pressed; }

    void press(const QList<Qt::Key> &keys)
    {
        m_pressed = keys;
        Q_EMIT changed();
    }

private:
    QList<Qt::Key> m_pressed;
};
