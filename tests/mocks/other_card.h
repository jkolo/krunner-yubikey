/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "virtual_oath_device.h"

/// A smart card without the OATH application
class OtherCard : public VirtualOathDevice
{
    QByteArray execute(const Command &) override { return statusWord(0x6A82); }
};

/// A smart card that cannot even be asked, like many bank cards and SIM cards
class T0Card : public OtherCard
{
    [[nodiscard]] bool usesT1() const override { return false; }
};
