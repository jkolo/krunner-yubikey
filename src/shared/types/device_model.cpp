/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "device_model.h"
#include "device_brand.h"
#include "yubikey_model.h"
#include <QString>

namespace YubiKeyOath {
namespace Shared {

QString deviceModelToString(quint32 modelCode)
{
    // Handle zero/unknown model code
    if (modelCode == 0x00000000) {
        return QStringLiteral("Unknown Device");
    }

    // Detect brand from model code
    // YubiKey: first byte 0x01-0x0F (series encoding)
    // Nitrokey: first byte 0x02 in high generation bits (collision with YubiKey FIPS)
    //           but distinguishable by full code pattern

    const quint8 generationByte = (modelCode >> 24) & 0xFF;

    // The top byte 0x02 is ambiguous: it is both YubiKeySeries::YubiKey5FIPS and
    // NitrokeyGeneration::NK3C. Disambiguate by the capability (FF) byte, since
    // NitrokeyModelDetector always encodes the full set 0x0F (FIDO2|OATH|OpenPGP|PIV),
    // whereas YubiKey FIPS codes use a different capability byte (e.g. 0x02000AFF).
    // (Heuristic — the cache stores only the numeric code, not the brand; persisting
    //  a brand column would be the robust fix. See TASK-038.)
    if (generationByte == 0x02) {
        const quint8 versionByte = (modelCode >> 16) & 0xFF;  // Nitrokey variant byte: 0x00
        const quint8 capByte = modelCode & 0xFF;              // Nitrokey capability signature: 0x0F
        if (versionByte == 0x00 && capByte == 0x0F) {
            // Nitrokey 3C — decode NFC from the ports/patch byte.
            QString base = QStringLiteral("Nitrokey 3C");
            const quint8 patchByte = (modelCode >> 8) & 0xFF;
            if (patchByte >= 0x0A) {  // 0x0A and above indicate NFC
                base += QStringLiteral(" NFC");
            }
            return base;
        }
    }

    // For all other cases (YubiKey, incl. 0x02 FIPS, or unknown), use the YubiKey converter
    return modelToString(modelCode);
}

} // namespace Shared
} // namespace YubiKeyOath
