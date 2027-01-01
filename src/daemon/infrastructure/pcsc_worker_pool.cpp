/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "pcsc_worker_pool.h"

#include <QMutexLocker>

#include <algorithm>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

namespace {

/// pcscd does not know more readers than that, and no key needs more than one thread
constexpr int MAX_THREADS = 16;

} // namespace

PcscWorkerPool::PcscWorkerPool()
{
    m_threads.setMaxThreadCount(MAX_THREADS);
}

PcscWorkerPool &PcscWorkerPool::instance()
{
    static PcscWorkerPool instance;
    return instance;
}

void PcscWorkerPool::submit(const QString &key, std::move_only_function<void()> operation, PcscOperationPriority priority)
{
    const QMutexLocker locker(&m_mutex);
    const auto [entry, isNew] = m_queues.try_emplace(key);
    Queue &queue = entry->second;
    const auto isLessUrgent = [priority](const Operation &other) { return other.priority < priority; };
    queue.insert(std::ranges::find_if(queue, isLessUrgent), Operation{.priority = priority, .run = std::move(operation)});
    if (isNew) {
        startWorker(key);
    }
}

bool PcscWorkerPool::waitForDone(int timeoutMs)
{
    return m_threads.waitForDone(timeoutMs);
}

void PcscWorkerPool::startWorker(const QString &key)
{
    m_threads.start([this, key] { runNext(key); });
}

void PcscWorkerPool::runNext(const QString &key)
{
    {
        Operation operation;
        {
            const QMutexLocker locker(&m_mutex);
            Queue &queue = m_queues[key];
            operation = std::move(queue.front());
            queue.erase(queue.begin());
        }
        operation.run();
        // Its destructor runs here, without the mutex, because it may do anything
    }

    const QMutexLocker locker(&m_mutex);
    if (m_queues[key].empty()) {
        m_queues.erase(key);
    } else {
        startWorker(key);  // before this one ends, so waitForDone() goes on waiting
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
