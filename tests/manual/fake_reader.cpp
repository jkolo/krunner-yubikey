/*
 * SPDX-FileCopyrightText: 2026 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/**
 * A driver for pcscd. Its only reader contains an emulated YubiKey, unless the file exists that UNPLUGGED names.
 */

#include <QByteArray>
#include <QFile>
#include <QString>

#include <algorithm>
#include <chrono>
#include <thread>

#include "mocks/virtual_yubikey.h"

#include <winscard.h>
#include <reader.h>
extern "C" {
#include <ifdhandler.h>
}

namespace {

/// Real keys take their time, too. In the meantime, other programs can connect.
constexpr std::chrono::milliseconds POWER_OFF_TIME(500);

const QByteArray ATR = QByteArray::fromHex("3bfd1300008131fe158073c021c057597562694b657940");

bool powered = false;

VirtualYubiKey &key()
{
    static VirtualYubiKey key(QStringLiteral("1234567890abcdef"));
    return key;
}

bool isPluggedIn()
{
    return !QFile::exists(qEnvironmentVariable("UNPLUGGED"));
}

RESPONSECODE giveAtr(PUCHAR atr, PDWORD length)
{
    std::ranges::copy(ATR, atr);
    *length = static_cast<DWORD>(ATR.size());
    return IFD_SUCCESS;
}

} // namespace

// pcscd never calls two of these at the same time for one reader
extern "C" {

RESPONSECODE IFDHCreateChannelByName(DWORD, LPSTR) { return IFD_SUCCESS; }
RESPONSECODE IFDHCreateChannel(DWORD, DWORD) { return IFD_SUCCESS; }
RESPONSECODE IFDHCloseChannel(DWORD) { return IFD_SUCCESS; }
RESPONSECODE IFDHSetCapabilities(DWORD, DWORD, DWORD, PUCHAR) { return IFD_NOT_SUPPORTED; }

RESPONSECODE IFDHControl(DWORD, DWORD, PUCHAR, DWORD, PUCHAR, DWORD, LPDWORD returned)
{
    *returned = 0;
    return IFD_ERROR_NOT_SUPPORTED;
}

RESPONSECODE IFDHGetCapabilities(DWORD, DWORD tag, PDWORD length, PUCHAR value)
{
    switch (tag) {
    case TAG_IFD_ATR:
    case SCARD_ATTR_ATR_STRING:
        return giveAtr(value, length);
    case TAG_IFD_SLOTS_NUMBER:
    case TAG_IFD_SIMULTANEOUS_ACCESS:
        *value = 1;
        *length = 1;
        return IFD_SUCCESS;
    default:
        return IFD_ERROR_TAG;
    }
}

RESPONSECODE IFDHSetProtocolParameters(DWORD, DWORD protocol, UCHAR, UCHAR, UCHAR, UCHAR)
{
    return protocol == SCARD_PROTOCOL_T1 ? IFD_SUCCESS : IFD_PROTOCOL_NOT_SUPPORTED;
}

RESPONSECODE IFDHPowerICC(DWORD, DWORD action, PUCHAR atr, PDWORD length)
{
    if (action != IFD_POWER_UP) {
        std::this_thread::sleep_for(POWER_OFF_TIME);
    }
    key().reset();
    powered = action != IFD_POWER_DOWN && isPluggedIn();
    if (powered) {
        return giveAtr(atr, length);
    }
    return action == IFD_POWER_DOWN ? IFD_SUCCESS : IFD_COMMUNICATION_ERROR;
}

RESPONSECODE IFDHTransmitToICC(DWORD, SCARD_IO_HEADER, PUCHAR command, DWORD commandLength, PUCHAR answer,
                               PDWORD answerLength, PSCARD_IO_HEADER)
{
    if (!powered || !isPluggedIn()) {
        *answerLength = 0;
        return IFD_COMMUNICATION_ERROR;
    }
    const QByteArray data = key().processApdu({reinterpret_cast<const char *>(command), static_cast<qsizetype>(commandLength)});
    if (static_cast<DWORD>(data.size()) > *answerLength) {
        return IFD_ERROR_INSUFFICIENT_BUFFER;
    }
    std::ranges::copy(data, answer);
    *answerLength = static_cast<DWORD>(data.size());
    return IFD_SUCCESS;
}

RESPONSECODE IFDHICCPresence(DWORD)
{
    return isPluggedIn() ? IFD_ICC_PRESENT : IFD_ICC_NOT_PRESENT;
}

} // extern "C"
