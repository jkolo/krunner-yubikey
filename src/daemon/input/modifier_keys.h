/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <KModifierKeyInfo>

#include <QList>
#include <QObject>
#include <QStringList>

namespace YubiKeyOath {
namespace Daemon {

/// The keys that change the meaning of others. While the user holds one, a typed code would start shortcuts instead.
class ModifierKeys : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    /// @return Those that are pressed now
    [[nodiscard]] virtual QList<Qt::Key> pressed() const = 0;

    /// @return The same as labels for the user
    [[nodiscard]] QStringList pressedLabels() const;

Q_SIGNALS:
    void changed();
};

/**
 * @brief Knows from KWin which keys are pressed
 *
 * It learns that a moment after it was created, so it has to exist before it is needed. With another compositor, no key
 * ever counts as pressed.
 */
class DesktopModifierKeys : public ModifierKeys
{
    Q_OBJECT

public:
    explicit DesktopModifierKeys(QObject *parent = nullptr);

    [[nodiscard]] QList<Qt::Key> pressed() const override;

private:
    KModifierKeyInfo m_info;
};

} // namespace Daemon
} // namespace YubiKeyOath
