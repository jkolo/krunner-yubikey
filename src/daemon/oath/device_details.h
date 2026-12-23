/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../oath_error.h"
#include "apdu.h"
#include "shared/types/device_model.h"
#include "shared/utils/version.h"

#include <functional>

namespace YubiKeyOath {
namespace Daemon {

/// What a key tells about itself
struct DeviceDetails {
    Shared::DeviceModel model;
    Shared::Version firmwareVersion;
    quint32 serialNumber = 0;  ///< 0 if the key does not tell it
    quint8 formFactor = 0;     ///< see formFactorToString(), 0 if the key does not tell it
    bool isComplete = true;    ///< False if an answer of the key got lost, so that some of this is only a guess
};

using CommandSender = std::function<OathResult<ResponseApdu>(const CommandApdu &command)>;

/**
 * @brief Asks other applications of a YubiKey, because the OATH application only tells its version
 *
 * The owner can have disabled each of them. The answer then contains what is known nevertheless.
 *
 * @param oathVersion What the OATH application tells. It is the version of the firmware, except for a YubiKey NEO.
 * @return CardGone if the key is gone. No other error matters, because the OATH application may work nevertheless.
 */
OathResult<DeviceDetails> readYubiKeyDetails(const CommandSender &send, const Shared::Version &oathVersion);

} // namespace Daemon
} // namespace YubiKeyOath
