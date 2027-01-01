/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QMutex>
#include <QString>
#include <QThreadPool>

#include <functional>
#include <map>
#include <vector>

namespace YubiKeyOath {
namespace Daemon {

/// What comes first if several operations wait for the same key
enum class PcscOperationPriority {
    Background,
    Normal,
    UserInteraction,  ///< Somebody waits for the result
};

/**
 * @brief Runs everything that talks to keys, because each answer can take as long as the user needs to touch the key
 *
 * Each key has a queue of its own. Its operations run one after the other, so a key that is busy takes a single thread,
 * however much waits for it, and the other keys go on working.
 *
 * Thread-safe.
 */
class PcscWorkerPool
{
public:
    static PcscWorkerPool &instance();
    Q_DISABLE_COPY_MOVE(PcscWorkerPool)

    /**
     * @param key Name of the queue: the ID of the key, or the reader as long as nobody knows what is in it. What can wait for
     *            something else than the key needs another one, see PasswordService::queueOf().
     * @param operation Is called in a worker thread. What it contains is destroyed there as well.
     */
    void submit(const QString &key, std::move_only_function<void()> operation, PcscOperationPriority priority = PcscOperationPriority::Normal);

    /**
     * @brief Waits until all queues are empty
     * @return False if that has taken longer
     */
    bool waitForDone(int timeoutMs = -1);

private:
    struct Operation {
        PcscOperationPriority priority = PcscOperationPriority::Normal;
        std::move_only_function<void()> run;
    };
    using Queue = std::vector<Operation>;  ///< The next one comes first

    PcscWorkerPool();
    ~PcscWorkerPool() = default;

    void startWorker(const QString &key);
    void runNext(const QString &key);

    QMutex m_mutex;  ///< For the queues
    std::map<QString, Queue> m_queues;  ///< Only of keys that have a worker. That one may be working on the last operation.
    QThreadPool m_threads;  ///< Destroyed first, because that waits for the workers
};

} // namespace Daemon
} // namespace YubiKeyOath
