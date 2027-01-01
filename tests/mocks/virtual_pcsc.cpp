/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "virtual_pcsc.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QGlobalStatic>
#include <QHash>
#include <QMutex>
#include <QThread>
#include <QWaitCondition>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <utility>

#include <winscard.h>

namespace {

constexpr auto PNP_READER = "\\\\?PnP?\\Notification";

struct Context {
    QMutex inCall;                 ///< locked during every call
    std::atomic<int> callers = 0;  ///< threads in a call or waiting for one
    bool waiting = false;          ///< inside SCardGetStatusChange()
    bool cancelled = false;
    bool lost = false;             ///< opened before the service was restarted
};

enum class Power {
    On,
    Off,   ///< the next SCardConnect() turns it on
    Lost,  ///< PC/SC believes that it is on
};

struct Reader {
    int id = 0;  ///< another one every time that a reader of this name comes
    std::shared_ptr<VirtualOathDevice> card = nullptr;
    Power power = Power::On;
    bool protocolAgreed = false;  ///< by whoever has connected last. A reset ends the agreement.
    DWORD cardEvents = 0;
    bool starting = false;  ///< not known yet whether there is a card in it
    SCARDHANDLE transactionOwner = 0;
};

struct Connection {
    std::shared_ptr<Context> context;
    std::shared_ptr<VirtualOathDevice> card;
    QString reader;
    int readerId = 0;
    LONG event = SCARD_S_SUCCESS;  ///< the error that tells what has happened to the card last
};

struct World {
    std::map<QString, Reader> readers;
    DWORD readerEvents = 1;
    int lastReaderId = 0;
    std::map<SCARDCONTEXT, std::shared_ptr<Context>> contexts;
    std::map<SCARDHANDLE, Connection> connections;
    long lastId = 0;
    bool serviceRunning = true;
    bool cardsStarting = true;
    bool cardsInUse = false;
    bool cardAwaited = false;
    std::function<void()> connectHook;
    std::function<void()> commandHook;
    std::function<long(const QByteArray &)> errorHook;
    std::function<void(const QByteArray &, QByteArray &)> answerHook;
    std::function<void()> listHook;
    QHash<QString, int> connected;
    int statusCalls = 0;
    int statusTimeouts = 0;
    QStringList misuse;
};

// fake_pcsc.cpp starts a thread that uses these two while the module is still being loaded
Q_GLOBAL_STATIC(World, world)
Q_GLOBAL_STATIC(QWaitCondition, changed)
QMutex mutex;        ///< protects the world
QMutex lookupMutex;  ///< every call takes it to find its context, and waits for the context with it
QMutex cardMutex;    ///< a card executes one command at a time

bool inGuiThread()
{
    return qApp && QThread::currentThread() == qApp->thread();
}

void report(const QString &problem)
{
    const QMutexLocker locker(&mutex);
    world->misuse.append(problem);
}

/// A call of a PC/SC function: waits for its context and keeps it locked
class Call
{
public:
    Call(const char *function, SCARDCONTEXT id)
    {
        const QMutexLocker lookupLocker(&lookupMutex);
        {
            const QMutexLocker locker(&mutex);
            const auto it = world->contexts.find(id);
            if (it == world->contexts.end()) {
                world->misuse.append(QStringLiteral("%1() with a context that is not open").arg(QLatin1String(function)));
                return;
            }
            m_context = it->second;
            ++m_context->callers;
        }
        lock(function);
    }

    Call(const char *function, SCARDHANDLE handle, std::optional<Connection> &connection)
    {
        const QMutexLocker lookupLocker(&lookupMutex);
        {
            const QMutexLocker locker(&mutex);
            const auto it = world->connections.find(handle);
            if (it == world->connections.end()) {
                world->misuse.append(QStringLiteral("%1() with a handle that is not open").arg(QLatin1String(function)));
                return;
            }
            connection = it->second;
            m_context = it->second.context;
            ++m_context->callers;
        }
        lock(function);
    }

    ~Call()
    {
        if (m_context) {
            --m_context->callers;
            m_context->inCall.unlock();
        }
    }

    Q_DISABLE_COPY_MOVE(Call)

    [[nodiscard]] LONG error() const
    {
        if (!m_context) {
            return SCARD_E_INVALID_HANDLE;
        }
        const QMutexLocker locker(&mutex);
        return m_context->lost ? SCARD_E_NO_SERVICE : SCARD_S_SUCCESS;
    }

    [[nodiscard]] Context &context() const { return *m_context; }

private:
    void lock(const char *function)
    {
        if (m_context->inCall.tryLock()) {
            return;
        }
        report(QStringLiteral("%1() waits for a context in use and stops all other calls").arg(QLatin1String(function)));
        m_context->inCall.lock();
    }

    std::shared_ptr<Context> m_context;
};

/// Reports calls that take long with a real card
void expectWorker(const char *function)
{
    if (inGuiThread()) {
        report(QStringLiteral("%1() in the GUI thread").arg(QLatin1String(function)));
    }
}

/// @return Why the service cannot do anything with a handle
LONG checkHandle(SCARDHANDLE handle)
{
    const Connection &connection = world->connections.at(handle);
    if (connection.context->lost) {
        return SCARD_E_NO_SERVICE;
    }
    const auto reader = world->readers.find(connection.reader);
    const bool isKnown = reader != world->readers.end() && reader->second.id == connection.readerId;
    return isKnown ? SCARD_S_SUCCESS : SCARD_E_INVALID_VALUE;
}

/// @return Why a handle cannot be used for the card
LONG checkCard(SCARDHANDLE handle)
{
    const LONG error = checkHandle(handle);
    return error == SCARD_S_SUCCESS ? world->connections.at(handle).event : error;
}

/// @param error Has come up after the call had begun
/// @return What the call returns then
LONG duringCall(LONG error)
{
    switch (error) {
    case SCARD_E_NO_SERVICE:
        return SCARD_F_COMM_ERROR;
    case SCARD_E_INVALID_VALUE:
        return SCARD_E_READER_UNAVAILABLE;
    default:
        return error;
    }
}

/// Tells all owners of a handle what has happened to the card, whatever they were told before
void announce(const Reader &reader, LONG event)
{
    for (auto &[handle, connection] : world->connections) {
        if (connection.readerId == reader.id) {
            connection.event = event;
        }
    }
}

/// Waits until no other application has a transaction on the card
std::map<QString, Reader>::iterator awaitReader(const Context &context, const QString &name)
{
    auto reader = world->readers.find(name);
    while (!context.lost && reader != world->readers.end()
           && (world->cardsInUse || reader->second.transactionOwner != 0)) {
        world->cardAwaited = true;
        changed->wait(&mutex);
        reader = world->readers.find(name);
    }
    return reader;
}

/// @return Whether the reader has something new for the caller
bool updateReaderState(SCARD_READERSTATE &state)
{
    const auto reader = world->readers.find(QString::fromUtf8(state.szReader));
    if (reader == world->readers.end()) {
        state.dwEventState = SCARD_STATE_UNKNOWN | SCARD_STATE_UNAVAILABLE;
        return !(state.dwCurrentState & SCARD_STATE_UNKNOWN);
    }
    if (reader->second.starting) {
        state.dwEventState = 0;
        return state.dwCurrentState == SCARD_STATE_UNAWARE;
    }
    const DWORD present = reader->second.card ? SCARD_STATE_PRESENT : SCARD_STATE_EMPTY;
    const DWORD absent = reader->second.card ? SCARD_STATE_EMPTY : SCARD_STATE_PRESENT;
    const DWORD knownEvents = state.dwCurrentState >> 16;
    state.dwEventState = (reader->second.cardEvents << 16) | present;
    return state.dwCurrentState == SCARD_STATE_UNAWARE
        || (state.dwCurrentState & (absent | SCARD_STATE_UNKNOWN))
        || (knownEvents != 0 && knownEvents != reader->second.cardEvents);
}

LONG transmit(SCARDHANDLE handle, const QByteArray &command, QByteArray &answer)
{
    std::optional<Connection> connection;
    const Call call("SCardTransmit", handle, connection);
    if (call.error() != SCARD_S_SUCCESS) {
        return call.error();
    }
    std::function<void()> hook;
    std::function<long(const QByteArray &)> errorHook;
    {
        const QMutexLocker locker(&mutex);
        if (const LONG error = checkCard(handle); error != SCARD_S_SUCCESS) {
            return error;
        }
        hook = world->commandHook;
        errorHook = world->errorHook;
    }
    if (hook) {
        hook();
    }
    if (const LONG error = errorHook ? errorHook(command) : SCARD_S_SUCCESS; error != SCARD_S_SUCCESS) {
        return error;
    }
    {
        const QMutexLocker locker(&mutex);
        if (const LONG error = checkCard(handle); error != SCARD_S_SUCCESS) {
            return duringCall(error);
        }
        const Reader &reader = world->readers.at(connection->reader);
        if (reader.transactionOwner != handle) {
            world->misuse.append(QStringLiteral("SCardTransmit() without a transaction"));
        }
        if (!reader.protocolAgreed) {
            return SCARD_E_PROTO_MISMATCH;
        }
        if (reader.power != Power::On) {
            return SCARD_E_NOT_TRANSACTED;
        }
    }
    {
        const QMutexLocker oneCommandAtATime(&cardMutex);
        answer = connection->card->processApdu(command);
    }
    // The key can have waited for a touch for long, and somebody has taken it away instead
    const QMutexLocker locker(&mutex);
    const LONG error = checkCard(handle);
    return error == SCARD_S_SUCCESS ? error : duringCall(error);
}

void endTransaction(const QString &readerName, SCARDHANDLE handle)
{
    const auto reader = world->readers.find(readerName);
    if (reader != world->readers.end() && reader->second.transactionOwner == handle) {
        reader->second.transactionOwner = 0;
        changed->wakeAll();
    }
}

} // namespace

namespace VirtualPcsc {

void reset()
{
    const QMutexLocker locker(&mutex);
    *world = World();
}

void plugIn(const QString &reader, const std::shared_ptr<VirtualOathDevice> &key)
{
    const QMutexLocker locker(&mutex);
    world->readers[reader] = {.id = ++world->lastReaderId, .card = key};
    ++world->readerEvents;
    changed->wakeAll();
}

void beginPlugIn(const QString &reader)
{
    const QMutexLocker locker(&mutex);
    world->readers[reader] = {.id = ++world->lastReaderId, .starting = true};
    changed->wakeAll();
}

void unplug(const QString &reader)
{
    const QMutexLocker locker(&mutex);
    world->readers.erase(reader);
    ++world->readerEvents;
    changed->wakeAll();
}

void placeCard(const QString &readerName, const std::shared_ptr<VirtualOathDevice> &key)
{
    const QMutexLocker locker(&mutex);
    const auto [it, isNew] = world->readers.try_emplace(readerName);
    Reader &reader = it->second;
    if (isNew) {
        reader.id = ++world->lastReaderId;
        ++world->readerEvents;
    }
    if (reader.card) {
        announce(reader, SCARD_W_REMOVED_CARD);
    }
    reader.card = key;
    reader.power = Power::On;
    reader.protocolAgreed = false;
    reader.transactionOwner = 0;
    ++reader.cardEvents;
    changed->wakeAll();
}

void takeCard(const QString &reader)
{
    placeCard(reader, nullptr);
}

void resetCard(const QString &readerName, Reset reset)
{
    const QMutexLocker locker(&mutex);
    const auto findCard = [&readerName] {
        const auto found = world->readers.find(readerName);
        return found != world->readers.end() && found->second.card ? &found->second : nullptr;
    };
    Reader *card = findCard();
    while (card && card->transactionOwner != 0) {
        changed->wait(&mutex);
        card = findCard();
    }
    if (!card) {
        return;
    }
    Reader &reader = *card;
    reader.card->reset();
    if (reset != Reset::WarmWhileConnecting && reset != Reset::PowerCutWhileConnecting) {
        announce(reader, SCARD_W_RESET_CARD);
    }
    // Agreeing on the protocol comes after the power cut then
    reader.protocolAgreed = reset == Reset::PowerCutWhileConnecting;
    switch (reset) {
    case Reset::Warm:
    case Reset::WarmWhileConnecting:
        break;
    case Reset::PowerCut:
    case Reset::PowerCutWhileConnecting:
        reader.power = Power::Off;
        break;
    case Reset::PowerLost:
        reader.power = Power::Lost;
        break;
    }
}

void setCardsStarting(bool starting)
{
    const QMutexLocker locker(&mutex);
    world->cardsStarting = starting;
}

void setServiceRunning(bool running)
{
    const QMutexLocker locker(&mutex);
    for (const auto &[id, context] : world->contexts) {
        context->lost = true;
    }
    for (auto &[name, reader] : world->readers) {
        reader.transactionOwner = 0;
    }
    world->serviceRunning = running;
    changed->wakeAll();
}

void restartService()
{
    setServiceRunning(true);
}

void setCardsInUse(bool inUse)
{
    const QMutexLocker locker(&mutex);
    world->cardsInUse = inUse;
    world->cardAwaited = false;
    changed->wakeAll();
}

bool isCardAwaited()
{
    const QMutexLocker locker(&mutex);
    return world->cardAwaited;
}

void setConnectHook(std::function<void()> hook)
{
    const QMutexLocker locker(&mutex);
    world->connectHook = std::move(hook);
}

void setCommandHook(std::function<void()> hook)
{
    const QMutexLocker locker(&mutex);
    world->commandHook = std::move(hook);
}

void setErrorHook(std::function<long(const QByteArray &)> hook)
{
    const QMutexLocker locker(&mutex);
    world->errorHook = std::move(hook);
}

void setAnswerHook(std::function<void(const QByteArray &, QByteArray &)> hook)
{
    const QMutexLocker locker(&mutex);
    world->answerHook = std::move(hook);
}

void setListHook(std::function<void()> hook)
{
    const QMutexLocker locker(&mutex);
    world->listHook = std::move(hook);
}

int connections(const QString &reader)
{
    const QMutexLocker locker(&mutex);
    return world->connected.value(reader);
}

int statusCalls()
{
    const QMutexLocker locker(&mutex);
    return world->statusCalls;
}

int statusTimeouts()
{
    const QMutexLocker locker(&mutex);
    return world->statusTimeouts;
}

int openHandles()
{
    const QMutexLocker locker(&mutex);
    return static_cast<int>(world->connections.size());
}

int openContexts()
{
    const QMutexLocker locker(&mutex);
    return static_cast<int>(world->contexts.size());
}

QStringList misuse()
{
    const QMutexLocker locker(&mutex);
    return world->misuse;
}

} // namespace VirtualPcsc

// ============================================================================
// The PC/SC functions
// ============================================================================

extern "C" {

LONG SCardEstablishContext(DWORD, LPCVOID, LPCVOID, LPSCARDCONTEXT id)
{
    const QMutexLocker lookupLocker(&lookupMutex);
    const QMutexLocker locker(&mutex);
    if (!world->serviceRunning) {
        return SCARD_E_NO_SERVICE;
    }
    *id = ++world->lastId;
    world->contexts[*id] = std::make_shared<Context>();
    return SCARD_S_SUCCESS;
}

LONG SCardReleaseContext(SCARDCONTEXT id)
{
    const Call call("SCardReleaseContext", id);
    if (call.error() == SCARD_E_INVALID_HANDLE) {
        return SCARD_E_INVALID_HANDLE;
    }
    const QMutexLocker locker(&mutex);
    if (call.context().callers > 1) {
        world->misuse.append(QStringLiteral("SCardReleaseContext() while another thread waits for this context"));
    }
    std::erase_if(world->connections, [&call](const auto &entry) {
        return entry.second.context.get() == &call.context();
    });
    world->contexts.erase(id);
    return SCARD_S_SUCCESS;
}

LONG SCardCancel(SCARDCONTEXT id)
{
    const QMutexLocker lookupLocker(&lookupMutex);
    const QMutexLocker locker(&mutex);
    const auto it = world->contexts.find(id);
    if (it == world->contexts.end()) {
        world->misuse.append(QStringLiteral("SCardCancel() with a context that is not open"));
        return SCARD_E_INVALID_HANDLE;
    }
    it->second->cancelled = it->second->waiting;
    changed->wakeAll();
    return SCARD_S_SUCCESS;
}

LONG SCardListReaders(SCARDCONTEXT id, LPCSTR, LPSTR names, LPDWORD length)
{
    const Call call("SCardListReaders", id);
    if (call.error() != SCARD_S_SUCCESS) {
        return call.error();
    }
    QByteArray list;
    std::function<void()> hook;
    {
        const QMutexLocker locker(&mutex);
        for (const auto &[name, reader] : world->readers) {
            list += name.toUtf8() + '\0';
        }
        hook = world->listHook;
    }
    if (hook) {
        hook();
    }
    if (list.isEmpty()) {
        return SCARD_E_NO_READERS_AVAILABLE;
    }
    list += '\0';
    const auto needed = static_cast<DWORD>(list.size());
    if (names && *length < needed) {
        *length = needed;
        return SCARD_E_INSUFFICIENT_BUFFER;
    }
    *length = needed;
    if (names) {
        std::ranges::copy(list, names);
    }
    return SCARD_S_SUCCESS;
}

LONG SCardGetStatusChange(SCARDCONTEXT id, DWORD timeout, SCARD_READERSTATE *readerStates, DWORD count)
{
    const Call call("SCardGetStatusChange", id);
    if (call.error() != SCARD_S_SUCCESS) {
        return call.error();
    }
    const std::span states(readerStates, count);
    const auto isPnp = [](const SCARD_READERSTATE &state) { return std::strcmp(state.szReader, PNP_READER) == 0; };

    const QMutexLocker locker(&mutex);
    ++world->statusCalls;
    for (const SCARD_READERSTATE &state : states) {
        if (!isPnp(state) && !world->readers.contains(QString::fromUtf8(state.szReader))) {
            return SCARD_E_UNKNOWN_READER;
        }
    }

    bool news = false;
    size_t knownReaders = world->readers.size();
    for (SCARD_READERSTATE &state : states) {
        state.dwEventState = 0;
        if (isPnp(state)) {
            const DWORD knownEvents = state.dwCurrentState >> 16;
            state.dwEventState = world->readerEvents << 16;
            if (knownEvents != 0 && knownEvents != world->readerEvents) {
                state.dwEventState |= SCARD_STATE_CHANGED;
                news = true;
            }
        }
    }

    const QDeadlineTimer deadline(timeout == INFINITE ? QDeadlineTimer(QDeadlineTimer::Forever)
                                                      : QDeadlineTimer(static_cast<qint64>(timeout)));
    Context &context = call.context();
    while (true) {
        for (SCARD_READERSTATE &state : states) {
            if (isPnp(state)) {
                if (world->readers.size() != knownReaders) {
                    knownReaders = world->readers.size();
                    state.dwEventState = (world->readerEvents << 16) | SCARD_STATE_CHANGED;
                    news = true;
                }
            } else if (updateReaderState(state)) {
                state.dwEventState |= SCARD_STATE_CHANGED;
                news = true;
            }
        }
        if (news) {
            return SCARD_S_SUCCESS;
        }
        context.waiting = true;
        const bool woken = changed->wait(&mutex, deadline);
        context.waiting = false;
        if (std::exchange(context.cancelled, false)) {
            return SCARD_E_CANCELLED;
        }
        if (context.lost) {
            return SCARD_F_COMM_ERROR;
        }
        if (!woken) {
            ++world->statusTimeouts;
            return SCARD_E_TIMEOUT;
        }
    }
}

LONG SCardConnect(SCARDCONTEXT id, LPCSTR readerName, DWORD shareMode, DWORD protocols, LPSCARDHANDLE handle, LPDWORD protocol)
{
    expectWorker("SCardConnect");
    const Call call("SCardConnect", id);
    if (call.error() != SCARD_S_SUCCESS) {
        return call.error();
    }
    const QString name = QString::fromUtf8(readerName);
    std::function<void()> hook;
    {
        const QMutexLocker locker(&mutex);
        const auto it = awaitReader(call.context(), name);
        if (call.context().lost) {
            return duringCall(SCARD_E_NO_SERVICE);
        }
        if (it == world->readers.end()) {
            return SCARD_E_UNKNOWN_READER;
        }
        Reader &reader = it->second;
        const bool toReaderOnly = shareMode == SCARD_SHARE_DIRECT;
        if (!reader.card && !toReaderOnly) {
            return SCARD_E_NO_SMARTCARD;
        }
        if (reader.power == Power::Off && world->cardsStarting && !toReaderOnly) {
            reader.power = Power::On;
        }
        if (reader.power != Power::On && !toReaderOnly) {
            return SCARD_W_UNPOWERED_CARD;
        }
        ++world->connected[name];
        if (!toReaderOnly && (protocols & (reader.card->usesT1() ? SCARD_PROTOCOL_T1 : SCARD_PROTOCOL_T0)) == 0) {
            return SCARD_E_PROTO_MISMATCH;
        }
        *handle = ++world->lastId;
        reader.protocolAgreed |= !toReaderOnly;
        *protocol = reader.protocolAgreed ? SCARD_PROTOCOL_T1 : SCARD_PROTOCOL_UNDEFINED;
        world->connections[*handle] = {.context = world->contexts[id], .card = reader.card, .reader = name, .readerId = reader.id};
        hook = world->connectHook;
    }
    if (hook) {
        hook();
    }
    return SCARD_S_SUCCESS;
}

LONG SCardReconnect(SCARDHANDLE handle, DWORD, DWORD, DWORD initialization, LPDWORD protocol)
{
    expectWorker("SCardReconnect");
    std::optional<Connection> connection;
    const Call call("SCardReconnect", handle, connection);
    if (call.error() != SCARD_S_SUCCESS) {
        return call.error();
    }
    const QMutexLocker locker(&mutex);
    awaitReader(call.context(), connection->reader);
    if (const LONG error = checkHandle(handle); error != SCARD_S_SUCCESS) {
        return error;
    }
    Reader &reader = world->readers.at(connection->reader);
    if (!reader.card) {
        return SCARD_E_NO_SMARTCARD;
    }
    if (initialization == SCARD_LEAVE_CARD) {
        if (reader.power != Power::On) {
            reader.power = Power::Lost;
            world->misuse.append(QStringLiteral("SCardReconnect() makes a card useless that has no power"));
        }
    } else {
        reader.card->reset();
        announce(reader, SCARD_W_RESET_CARD);
        if (!world->cardsStarting) {
            return SCARD_W_UNRESPONSIVE_CARD;
        }
        reader.power = Power::On;
    }
    Connection &renewed = world->connections.at(handle);
    renewed.card = reader.card;
    renewed.event = SCARD_S_SUCCESS;
    reader.protocolAgreed = true;
    *protocol = SCARD_PROTOCOL_T1;
    return SCARD_S_SUCCESS;
}

LONG SCardDisconnect(SCARDHANDLE handle, DWORD)
{
    std::optional<Connection> connection;
    const Call call("SCardDisconnect", handle, connection);
    if (!connection) {
        return SCARD_E_INVALID_HANDLE;
    }
    const QMutexLocker locker(&mutex);
    endTransaction(connection->reader, handle);
    world->connections.erase(handle);
    return SCARD_S_SUCCESS;
}

LONG SCardStatus(SCARDHANDLE handle, LPSTR, LPDWORD, LPDWORD state, LPDWORD protocol, LPBYTE, LPDWORD)
{
    std::optional<Connection> connection;
    const Call call("SCardStatus", handle, connection);
    if (call.error() != SCARD_S_SUCCESS) {
        return call.error();
    }
    const QMutexLocker locker(&mutex);
    if (const LONG error = checkCard(handle); error != SCARD_S_SUCCESS) {
        return error == SCARD_E_INVALID_VALUE ? SCARD_E_READER_UNAVAILABLE : error;
    }
    const Reader &reader = world->readers.at(connection->reader);
    if (state) {
        *state = reader.power == Power::On ? SCARD_PRESENT | SCARD_POWERED | SCARD_NEGOTIABLE : SCARD_PRESENT;
    }
    if (protocol) {
        *protocol = reader.protocolAgreed ? SCARD_PROTOCOL_T1 : SCARD_PROTOCOL_UNDEFINED;
    }
    return SCARD_S_SUCCESS;
}

LONG SCardBeginTransaction(SCARDHANDLE handle)
{
    expectWorker("SCardBeginTransaction");
    for (bool isWaiting = false; true; isWaiting = true) {
        {
            std::optional<Connection> connection;
            const Call call("SCardBeginTransaction", handle, connection);
            if (const LONG error = call.error(); error != SCARD_S_SUCCESS) {
                return isWaiting ? duringCall(error) : error;
            }
            const QMutexLocker locker(&mutex);
            if (const LONG error = checkCard(handle); error != SCARD_S_SUCCESS) {
                return error;
            }
            SCARDHANDLE &owner = world->readers.at(connection->reader).transactionOwner;
            if (!world->cardsInUse && (owner == 0 || owner == handle)) {
                owner = handle;
                return SCARD_S_SUCCESS;
            }
            world->cardAwaited = true;
        }
        // pcsc-lite polls as well, without keeping the context locked
        QThread::msleep(5);
    }
}

LONG SCardEndTransaction(SCARDHANDLE handle, DWORD)
{
    std::optional<Connection> connection;
    const Call call("SCardEndTransaction", handle, connection);
    if (call.error() != SCARD_S_SUCCESS) {
        return call.error();
    }
    const QMutexLocker locker(&mutex);
    endTransaction(connection->reader, handle);
    return checkCard(handle);
}

LONG SCardTransmit(SCARDHANDLE handle, const SCARD_IO_REQUEST *, LPCBYTE command, DWORD commandLength,
                   SCARD_IO_REQUEST *, LPBYTE response, LPDWORD responseLength)
{
    expectWorker("SCardTransmit");
    const QByteArray apdu(reinterpret_cast<const char *>(command), static_cast<qsizetype>(commandLength));
    QByteArray answer;
    if (const LONG error = transmit(handle, apdu, answer); error != SCARD_S_SUCCESS) {
        return error;
    }
    std::function<void(const QByteArray &, QByteArray &)> hook;
    {
        const QMutexLocker locker(&mutex);
        hook = world->answerHook;
    }
    if (hook) {
        hook(apdu, answer);
    }
    std::ranges::copy(answer, response);
    *responseLength = static_cast<DWORD>(answer.size());
    return SCARD_S_SUCCESS;
}

} // extern "C"
