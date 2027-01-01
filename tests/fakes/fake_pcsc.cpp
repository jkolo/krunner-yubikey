/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * The PC/SC functions for a daemon in a process of its own. libpcsclite hands all calls to this module instead of pcscd if
 * LIBPCSCLITE_DELEGATE contains its path. Each line of the standard input changes something:
 *
 *   plug in [<password>]  the same YubiKey every time, with the HOTP account "GitHub:user"
 *   unplug
 *   add other key         another YubiKey in another reader
 *   tell more             what the YubiKey is, which it has kept for itself until now: a 5C NFC with a serial number
 *   use                   another application has a transaction on the key. Answers with a line.
 *   release               the end of that transaction
 *   wait                  answers with a line as soon as the daemon wants to use the key, too
 */

#include <QByteArray>
#include <QFile>
#include <QString>

#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>

#include <unistd.h>

#include "mocks/virtual_pcsc.h"
#include "mocks/virtual_yubikey.h"

#include <winscard.h>

// libpcsclite refuses a module without these. The daemon does not use them.
extern "C" {
LONG SCardControl(SCARDHANDLE, DWORD, LPCVOID, DWORD, LPVOID, DWORD, LPDWORD) { return SCARD_E_UNSUPPORTED_FEATURE; }
LONG SCardFreeMemory(SCARDCONTEXT, LPCVOID) { return SCARD_E_UNSUPPORTED_FEATURE; }
LONG SCardGetAttrib(SCARDHANDLE, DWORD, LPBYTE, LPDWORD) { return SCARD_E_UNSUPPORTED_FEATURE; }
LONG SCardIsValidContext(SCARDCONTEXT) { return SCARD_E_UNSUPPORTED_FEATURE; }
LONG SCardListReaderGroups(SCARDCONTEXT, LPSTR, LPDWORD) { return SCARD_E_UNSUPPORTED_FEATURE; }
LONG SCardSetAttrib(SCARDHANDLE, DWORD, LPCBYTE, DWORD) { return SCARD_E_UNSUPPORTED_FEATURE; }
}

namespace {

const QString READER = QStringLiteral("Yubico YubiKey OTP+FIDO+CCID 00 00");

void answer(const char *text)
{
    std::puts(text);
    std::fflush(stdout);
}

void obeyStandardInput()
{
    const auto key = std::make_shared<VirtualYubiKey>(QStringLiteral("1234567890abcdef"));
    key->addAccount({.name = "GitHub:user", .type = YubiKeyOath::Shared::OathType::HOTP});
    // Real keys take their time, too
    VirtualPcsc::setCommandHook([] { std::this_thread::sleep_for(std::chrono::milliseconds(5)); });

    // Not std::cin: exit() would wait for it until the next line comes
    QFile input;
    if (!input.open(STDIN_FILENO, QIODevice::ReadOnly | QIODevice::Unbuffered)) {
        return;
    }
    for (QByteArray line = input.readLine(); !line.isEmpty(); line = input.readLine()) {
        const QString command = QString::fromUtf8(line.trimmed());
        if (command.startsWith(QStringLiteral("plug in"))) {
            if (const QString password = command.section(QLatin1Char(' '), 2); !password.isEmpty()) {
                key->setPassword(password);
            }
            VirtualPcsc::plugIn(READER, key);
        } else if (command == QStringLiteral("add other key")) {
            VirtualPcsc::plugIn(QStringLiteral("Another reader"), std::make_shared<VirtualYubiKey>(QStringLiteral("fedcba0987654321")));
        } else if (command == QStringLiteral("unplug")) {
            VirtualPcsc::unplug(READER);
        } else if (command == QStringLiteral("tell more")) {
            key->setManagementPages({QByteArray::fromHex("0102033f 020400bc614e 040103 0503050403 0d02033f")});
        } else if (command == QStringLiteral("use")) {
            VirtualPcsc::setCardsInUse(true);
            answer("The key is in use");
        } else if (command == QStringLiteral("release")) {
            VirtualPcsc::setCardsInUse(false);
        } else if (command == QStringLiteral("wait")) {
            while (!VirtualPcsc::isCardAwaited()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            answer("The daemon waits for the key");
        } else {
            qFatal("fake_pcsc does not know the command \"%s\"", qUtf8Printable(command));
        }
    }
}

// The module gets loaded when the daemon uses PC/SC for the first time
[[maybe_unused]] const bool started = [] {
    std::thread(obeyStandardInput).detach();
    return true;
}();

} // namespace
