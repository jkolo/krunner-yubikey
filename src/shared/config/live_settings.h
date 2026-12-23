/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "oath_settings.h"

namespace YubiKeyOath {
namespace Shared {

/// The settings, always as they are in the file
class LiveSettings : public OathSettings
{
    Q_OBJECT

public:
    explicit LiveSettings(QObject *parent = nullptr);
};

} // namespace Shared
} // namespace YubiKeyOath
