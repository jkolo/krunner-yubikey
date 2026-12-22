/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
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
 * - A reader is listed before it is known whether there is a card in it.
 * - If the service stops during SCardGetStatusChange(), that call fails with another error than later ones.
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

/// While true, another application has a transaction on every card
void setCardsInUse(bool inUse);
/// @return Whether somebody has begun to wait for this application
bool isCardAwaited();

/// Called without locks before a command reaches a key
void setCommandHook(std::function<void()> hook);
/// Called without locks after a key has answered. The caller gets what the hook makes of the answer.
void setAnswerHook(std::function<void(const QByteArray &command, QByteArray &answer)> hook);
/// Called without locks after the readers were listed, before the caller gets the list
void setListHook(std::function<void()> hook);

int connections(const QString &reader);  ///< how often a card in this reader was connected to
int statusCalls();                       ///< how often SCardGetStatusChange() was called
int statusTimeouts();                    ///< how often it returned because nothing had changed
int openHandles();
int openContexts();

/// What would crash, hang or block other threads or the user interface with the real library
QStringList misuse();

} // namespace VirtualPcsc
