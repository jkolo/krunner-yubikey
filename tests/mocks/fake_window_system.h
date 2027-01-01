/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QList>
#include <QString>

/// Stands in for the functions of KWindowSystem with which a window asks for the focus. A test that uses it contains them.
namespace FakeWindowSystem {

struct Activation {
    QString window;  ///< Its title
    QString token;  ///< From the program that the user is working with

    bool operator==(const Activation &) const = default;
};

/// @return What the windows have asked for since clear()
QList<Activation> activations();
void clear();

} // namespace FakeWindowSystem
