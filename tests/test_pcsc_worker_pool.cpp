/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QMutex>
#include <QSemaphore>
#include <QTest>

#include <atomic>
#include <memory>

#include "daemon/infrastructure/pcsc_worker_pool.h"

using namespace YubiKeyOath::Daemon;

class TestPcscWorkerPool : public QObject
{
    Q_OBJECT

    /// @return An operation that only tells that it has run
    std::function<void()> note(const QString &name)
    {
        return [this, name] {
            const QMutexLocker locker(&m_mutex);
            m_done << name;
        };
    }

private Q_SLOTS:
    void init()
    {
        QVERIFY(m_pool.waitForDone(5000));
        m_done.clear();
    }

    void testRunsInAnotherThread()
    {
        std::atomic<QThread *> thread = nullptr;

        m_pool.submit("key", [&thread] { thread = QThread::currentThread(); });

        QVERIFY(m_pool.waitForDone(5000));
        QVERIFY(thread);
        QVERIFY(thread != QThread::currentThread());
    }

    void testRunsOneOperationOfAKeyAtATime()
    {
        std::atomic<int> running = 0;
        std::atomic<int> most = 0;
        for (int i = 0; i < 10; ++i) {
            m_pool.submit("key", [&running, &most] {
                most = std::max(most.load(), ++running);
                QThread::msleep(5);
                --running;
            });
        }

        QVERIFY(m_pool.waitForDone(5000));
        QCOMPARE(most, 1);
    }

    /// What the user waits for comes before everything else that waits for the same key
    void testUrgentOperationsComeFirst()
    {
        QSemaphore isFree;
        m_pool.submit("key", [&isFree] { isFree.acquire(); });
        QThread::msleep(20);  // or else the first one could still wait, too

        m_pool.submit("key", note("background"), PcscOperationPriority::Background);
        m_pool.submit("key", note("normal"), PcscOperationPriority::Normal);
        m_pool.submit("key", note("user"), PcscOperationPriority::UserInteraction);
        m_pool.submit("key", note("normal, later"), PcscOperationPriority::Normal);
        isFree.release();

        QVERIFY(m_pool.waitForDone(5000));
        QCOMPARE(m_done, QStringList({"user", "normal", "normal, later", "background"}));
    }

    void testBusyKeysDoNotHoldUpOthers()
    {
        QSemaphore isFree;
        QSemaphore otherDone;
        constexpr int KEYS = 8;
        constexpr int OPERATIONS = 5;
        for (int key = 0; key < KEYS; ++key) {
            for (int i = 0; i < OPERATIONS; ++i) {
                m_pool.submit(QString::number(key), [&isFree] { isFree.acquire(); });
            }
        }

        m_pool.submit("key", [&otherDone] { otherDone.release(); });

        const bool isDone = otherDone.tryAcquire(1, 2000);
        isFree.release(KEYS * OPERATIONS);
        QVERIFY(m_pool.waitForDone(5000));
        QVERIFY(isDone);
    }

    /// The last thing that an operation contains can be a lease, whose end makes other things happen
    void testOperationsCanSubmitOthers()
    {
        auto lease = std::shared_ptr<void>(nullptr, [this](void *) { m_pool.submit("key", note("from its destructor")); });

        m_pool.submit("key", [this, lease = std::move(lease)] { m_pool.submit("key", note("from the operation")); });

        QVERIFY(m_pool.waitForDone(5000));
        QCOMPARE(m_done, QStringList({"from the operation", "from its destructor"}));
    }

    void testWaitingCanTakeTooLong()
    {
        QSemaphore isFree;
        m_pool.submit("key", [&isFree] { isFree.acquire(); });

        QVERIFY(!m_pool.waitForDone(50));

        isFree.release();
        QVERIFY(m_pool.waitForDone(5000));
    }

private:
    PcscWorkerPool &m_pool = PcscWorkerPool::instance();
    QMutex m_mutex;  ///< For what comes next
    QStringList m_done;
};

QTEST_GUILESS_MAIN(TestPcscWorkerPool)
#include "test_pcsc_worker_pool.moc"
