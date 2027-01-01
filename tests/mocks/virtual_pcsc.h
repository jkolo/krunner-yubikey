/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "virtual_oath_device.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

/**
 * @brief Virtual card readers for tests
 *
 * A test that compiles virtual_pcsc.cpp gets its PC/SC functions from there instead of libpcsclite.
 * They follow pcsc-lite 2.5.5 where the daemon depends on it:
 * - Every call keeps its context locked, and SCardGetStatusChange() does so for as long as it waits.
 *   A thread that waits for such a context stops all other PC/SC calls of the process.
 * - SCardConnect() and SCardBeginTransaction() wait while another application has a transaction.
 * - A card handle stays dead after its key was removed, even if the key comes back.
 * - The reader of a USB key disappears together with the key. The handle is not only dead then, but unknown,
 *   for which there are other errors.
 * - After another application has reset a card, everything is refused that uses a handle from before. In a reader
 *   that stays, this includes the handle of an earlier card, which does not tell any more that this card is gone.
 *   Whoever connects to the card during that reset is not told about it, but cannot send commands either.
 * - SCardConnect() turns the power of a card on again. SCardReconnect() with SCARD_LEAVE_CARD does not, but
 *   PC/SC then believes that the card has power, and nobody can connect to it until somebody resets it.
 * - Nobody can connect to a card that does not know the protocol.
 * - A reader is listed before it is known whether there is a card in it.
 * - If the service stops during a call, that call fails with another error than later ones.
 * - SCardGetStatusChange() tells about readers that came or went between two calls only if the
 *   caller hands back the number of reader events that it got from the previous call.
 *
 * The functions can be called from any thread.
 */
namespace VirtualPcsc {

/// Starts over: no readers, no hooks, nothing counted
void reset();

/// Plugs in a USB key, which is a reader with a card in it
void plugIn(const QString &reader, const std::shared_ptr<VirtualOathDevice> &key);
/// Lists the reader of a USB key that still starts up. Call plugIn() when it is ready.
void beginPlugIn(const QString &reader);
void unplug(const QString &reader);

/// Adds a reader without a card, or takes away or puts back the card of a reader (NFC)
void placeCard(const QString &reader, const std::shared_ptr<VirtualOathDevice> &key);
void takeCard(const QString &reader);

/// Makes all contexts and card handles useless, and while false no new context can be opened
void setServiceRunning(bool running);
void restartService();

/// What other applications can do to a card
enum class Reset {
    Warm,       ///< disconnect with SCARD_RESET_CARD
    PowerCut,   ///< disconnect with SCARD_UNPOWER_CARD, like ykman
    PowerLost,  ///< the same, before one more application uses SCardReconnect() with SCARD_LEAVE_CARD, like OpenSC
    // The same while somebody connects, so nobody tells the owner of that connection
    WarmWhileConnecting,
    PowerCutWhileConnecting,
};
/// Waits for the end of a transaction before. Does nothing if the card is gone by then.
void resetCard(const QString &reader, Reset reset);

/// While false, a card does not start when its power is turned on
void setCardsStarting(bool starting);

/// While true, another application has a transaction on every card
void setCardsInUse(bool inUse);
/// @return Whether somebody has begun to wait for this application
bool isCardAwaited();

/// Called without locks after SCardConnect() has found a card, before the caller gets the handle
void setConnectHook(std::function<void()> hook);
/// Called without locks before a command reaches a key
void setCommandHook(std::function<void()> hook);
/// Called without locks before a command reaches a key. If the hook returns an error of PC/SC, the command gets lost.
void setErrorHook(std::function<long(const QByteArray &command)> hook);
/// Called without locks after a key has answered. The caller gets what the hook makes of the answer.
void setAnswerHook(std::function<void(const QByteArray &command, QByteArray &answer)> hook);
/// Called without locks after the readers were listed, before the caller gets the list
void setListHook(std::function<void()> hook);

int connections(const QString &reader);  ///< how often somebody has tried to connect to a card in this reader
int statusCalls();                       ///< how often SCardGetStatusChange() was called
int statusTimeouts();                    ///< how often it returned because nothing had changed
int openHandles();
int openContexts();

/// What would crash, hang or block other threads or the user interface with the real library, or disturb other programs
QStringList misuse();

} // namespace VirtualPcsc
