/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QElapsedTimer>
#include <QPointer>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QtConcurrent>

#include <algorithm>
#include <atomic>
#include <limits>
#include <memory>
#include <thread>

#include <winscard.h>

#include "daemon/infrastructure/pcsc_worker_pool.h"
#include "daemon/oath/oath_device.h"
#include "daemon/oath/oath_device_manager.h"
#include "helpers/log_capture.h"
#include "helpers/outcome.h"
#include "mocks/other_card.h"
#include "mocks/virtual_nitrokey.h"
#include "mocks/virtual_pcsc.h"
#include "mocks/virtual_yubikey.h"
#include "oath_settings.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString KEY_ID = QStringLiteral("1234567890abcdef");
const QString OTHER_KEY_ID = QStringLiteral("fedcba0987654321");
const QString READER = QStringLiteral("Yubico YubiKey OTP+FIDO+CCID 00 00");
const QString OTHER_READER = QStringLiteral("Yubico YubiKey OTP+FIDO+CCID 01 00");
const QString NFC_READER = QStringLiteral("Some NFC reader 00 00");
/// Of all Nitrokeys with firmware before 1.5, which do not tell which one they are
const QString OLD_NITROKEY_ID = QStringLiteral("4e6974726f6b6579");
const QString NAME = QStringLiteral("GitHub:user");
const QByteArray CALCULATE_ALL = QByteArray::fromHex("00a40001");

/// Tells nothing but the version of its OATH application, 5.4.3
class NamelessKey : public VirtualOathDevice
{
    QByteArray execute(const Command &) override { return QByteArray::fromHex("79030504039000"); }
};

std::shared_ptr<VirtualOathDevice> makeKey(const QString &id)
{
    auto key = std::make_shared<VirtualYubiKey>(id);
    key->addAccount({.name = NAME.toUtf8()});
    return key;
}

/// Holds back one command to a key until the test lets it go on
class HeldCommand
{
public:
    /// @param skip How many commands may pass before
    explicit HeldCommand(int skip = 0)
        : m_skip(skip)
    {
        VirtualPcsc::setCommandHook([this] {
            if (m_skip.fetch_sub(1) == 0) {
                m_held.release();
                m_letGo.acquire();
            }
        });
    }

    ~HeldCommand()
    {
        letGo();
        VirtualPcsc::setCommandHook({});
        // The worker can still be in the hook
        PcscWorkerPool::instance().waitForDone();
    }

    Q_DISABLE_COPY_MOVE(HeldCommand)

    [[nodiscard]] bool isHeld() const { return m_held.available() > 0; }

    void letGo()
    {
        if (!m_done.exchange(true)) {
            m_letGo.release();
        }
    }

private:
    std::atomic<int> m_skip;
    QSemaphore m_held;
    QSemaphore m_letGo;
    std::atomic<bool> m_done = false;
};

} // namespace

/**
 * @brief Tests how OathDeviceManager follows keys that come and go
 *
 * Runs the real manager, monitor, device and session code with virtual readers.
 */
class TestOathDeviceManager : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        VirtualPcsc::reset();
        m_settings.setDefaults();
        m_key = makeKey(KEY_ID);
        m_manager = std::make_unique<OathDeviceManager>(m_settings);
        m_connected = std::make_unique<QSignalSpy>(m_manager.get(), &OathDeviceManager::deviceConnected);
        m_disconnected = std::make_unique<QSignalSpy>(m_manager.get(), &OathDeviceManager::deviceDisconnected);
    }

    void cleanup()
    {
        m_manager.reset();
        PcscWorkerPool::instance().waitForDone();
        QCOMPARE(VirtualPcsc::misuse(), QStringList());
        QCOMPARE(VirtualPcsc::openHandles(), 0);
        QCOMPARE(VirtualPcsc::openContexts(), 0);
    }

    void testConnectsKeyPresentAtStart()
    {
        VirtualPcsc::plugIn(READER, m_key);

        m_manager->startMonitoring();

        QTRY_COMPARE(m_connected->count(), 1);
        QCOMPARE(m_connected->first().first().toString(), KEY_ID);
        // Signals to an object that lives in a worker thread would never arrive
        QCOMPARE(m_manager->getDevice(KEY_ID)->thread(), thread());
    }

    void testRecognizesNitrokeys_data()
    {
        QTest::addColumn<QString>("reader");
        QTest::addColumn<Version>("application");
        QTest::newRow("by the name of the reader")
            << QStringLiteral("Nitrokey Nitrokey 3 [CCID/ICCD Interface] 00 00") << Version(4, 10, 0);
        QTest::newRow("by the serial number in its answer") << NFC_READER << Version(4, 11, 0);
    }

    void testRecognizesNitrokeys()
    {
        QFETCH(const QString, reader);
        QFETCH(const Version, application);
        VirtualPcsc::plugIn(reader, std::make_shared<VirtualNitrokey>(KEY_ID, application));

        m_manager->startMonitoring();

        QTRY_COMPARE(m_connected->count(), 1);
        const OathDevice *const device = m_manager->getDevice(m_connected->first().first().toString());
        QVERIFY(device);
        QCOMPARE(device->deviceModel().brand(), DeviceBrand::Nitrokey);
    }

    void testDoesNotComplainAboutOtherCards_data()
    {
        QTest::addColumn<std::shared_ptr<VirtualOathDevice>>("card");
        QTest::newRow("no OATH application") << std::shared_ptr<VirtualOathDevice>(std::make_shared<OtherCard>());
        QTest::newRow("other protocol") << std::shared_ptr<VirtualOathDevice>(std::make_shared<T0Card>());
    }

    void testDoesNotComplainAboutOtherCards()
    {
        QFETCH(const std::shared_ptr<VirtualOathDevice>, card);
        const LogCapture log;
        VirtualPcsc::plugIn(OTHER_READER, card);

        m_manager->startMonitoring();

        QTRY_VERIFY(!log.messagesWith("No key in").isEmpty());
        QCOMPARE(log.warnings(), QStringList());
    }

    void testIgnoresKeyWithoutId()
    {
        const LogCapture log;
        VirtualPcsc::placeCard(NFC_READER, std::make_shared<NamelessKey>());

        m_manager->startMonitoring();

        QTRY_COMPARE(log.warnings().size(), 1);
        QVERIFY2(log.warnings().first().contains("does not tell any ID"), qPrintable(log.warnings().first()));
        QCOMPARE(m_connected->count(), 0);
    }

    void testPausesBetweenCommands_data()
    {
        QTest::addColumn<int>("pause");
        QTest::newRow("full speed") << 0;
        QTest::newRow("with pauses") << 30;
    }

    /// For readers that make mistakes otherwise. The first commands of a key are as important as the later ones.
    void testPausesBetweenCommands()
    {
        QFETCH(const int, pause);
        m_settings.setPcscRateLimitMs(pause);
        QMutex mutex;
        QList<qint64> times;
        QElapsedTimer timer;
        timer.start();
        VirtualPcsc::setCommandHook([&] {
            const QMutexLocker locker(&mutex);
            times.append(timer.elapsed());
        });
        // Recognized as a Nitrokey only by its answers, for which it gets another kind of session
        VirtualPcsc::plugIn(NFC_READER, std::make_shared<VirtualNitrokey>(KEY_ID));

        m_manager->startMonitoring();
        QTRY_COMPARE(m_connected->count(), 1);
        m_manager->readCredentials(*m_manager->getDevice(m_connected->first().first().toString()));
        finishWork();

        const QMutexLocker locker(&mutex);
        QCOMPARE_GE(times.size(), 4);
        qint64 shortest = std::numeric_limits<qint64>::max();  // a busy machine makes others longer
        for (qsizetype i = 1; i < times.size(); ++i) {
            shortest = std::min(shortest, times.at(i) - times.at(i - 1));
        }
        QCOMPARE_GE(shortest, pause);
        QCOMPARE_LT(shortest, pause + 30);
    }

    void testConnectsEachKeyOnce()
    {
        HeldCommand connecting;
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTRY_VERIFY(connecting.isHeld());

        VirtualPcsc::plugIn(OTHER_READER, makeKey(OTHER_KEY_ID));
        QTRY_COMPARE(VirtualPcsc::connections(OTHER_READER), 1);
        connecting.letGo();

        QTRY_COMPARE(m_connected->count(), 2);
        finishWork();
        QCOMPARE(VirtualPcsc::connections(READER), 1);
        QCOMPARE(m_connected->count(), 2);
    }

    /// The key comes at the one moment when the monitor is not waiting for changes
    void testNoticesKeyThatComesAfterFirstListing()
    {
        VirtualPcsc::setListHook([this, plugged = std::make_shared<std::atomic<bool>>(false)] {
            const bool inMonitor = QThread::currentThread() != thread();
            if (inMonitor && !plugged->exchange(true)) {
                VirtualPcsc::plugIn(READER, m_key);
            }
        });

        m_manager->startMonitoring();

        QTRY_COMPARE(m_connected->count(), 1);
    }

    void testNoticesKeyBetweenTwoWaitsWithoutDelay()
    {
        VirtualPcsc::plugIn(READER, m_key);
        VirtualPcsc::setListHook([this, otherKey = makeKey(OTHER_KEY_ID), calls = std::make_shared<std::atomic<int>>(0)] {
            const bool inMonitor = QThread::currentThread() != thread();
            // It asks for the length of the list first, and then for the list
            if (inMonitor && VirtualPcsc::statusCalls() == 1 && ++*calls == 2) {
                VirtualPcsc::plugIn(OTHER_READER, otherKey);
            }
        });
        std::atomic<int> timeouts = -1;
        connect(m_manager->findChild<CardReaderMonitor *>(), &CardReaderMonitor::cardInserted,
                this, [&timeouts](const QString &reader) {
            if (reader == OTHER_READER) {
                timeouts = VirtualPcsc::statusTimeouts();
            }
        }, Qt::DirectConnection);

        m_manager->startMonitoring();

        QTRY_COMPARE(m_connected->count(), 2);
        QCOMPARE(timeouts.load(), 0);
    }

    void testFollowsCardOnReader()
    {
        VirtualPcsc::placeCard(READER, nullptr);
        m_manager->startMonitoring();

        VirtualPcsc::placeCard(READER, m_key);
        QTRY_COMPARE(m_connected->count(), 1);

        VirtualPcsc::takeCard(READER);
        QTRY_COMPARE(m_disconnected->count(), 1);
        QVERIFY(!m_manager->getDevice(KEY_ID));
    }

    void testNoticesQuickReplacement_data()
    {
        QTest::addColumn<bool>("isNfc");
        QTest::newRow("USB") << false;
        QTest::newRow("NFC") << true;
    }

    /// Everything looks the same as before when the monitor looks again
    void testNoticesQuickReplacement()
    {
        QFETCH(const bool, isNfc);
        const auto insert = isNfc ? VirtualPcsc::placeCard : VirtualPcsc::plugIn;
        const auto remove = isNfc ? VirtualPcsc::takeCard : VirtualPcsc::unplug;
        insert(READER, m_key);
        m_manager->startMonitoring();
        QTRY_COMPARE(m_connected->count(), 1);

        VirtualPcsc::setListHook([insert, remove, replaced = std::make_shared<std::atomic<bool>>(false)] {
            if (!replaced->exchange(true)) {
                remove(READER);
                insert(READER, makeKey(OTHER_KEY_ID));
            }
        });

        QTRY_COMPARE(m_connected->count(), 2);
        QCOMPARE(m_manager->getConnectedDeviceIds(), QStringList(OTHER_KEY_ID));
    }

    void testNoticesReplacementDuringRequest_data()
    {
        QTest::addColumn<std::shared_ptr<VirtualOathDevice>>("newCard");
        QTest::addColumn<QStringList>("connected");
        QTest::newRow("key") << makeKey(OTHER_KEY_ID) << QStringList(OTHER_KEY_ID);
        QTest::newRow("card without the application")
            << std::shared_ptr<VirtualOathDevice>(std::make_shared<OtherCard>()) << QStringList();
    }

    /// If another program resets the new card at once, the old connection does not tell any more that its card is gone
    void testNoticesReplacementDuringRequest()
    {
        QFETCH(const std::shared_ptr<VirtualOathDevice>, newCard);
        QFETCH(const QStringList, connected);
        VirtualPcsc::placeCard(READER, m_key);
        m_manager->startMonitoring();
        QTRY_COMPARE(m_connected->count(), 1);
        const DeviceLease lease = m_manager->acquireDevice(KEY_ID);

        VirtualPcsc::placeCard(READER, newCard);
        VirtualPcsc::resetCard(READER, VirtualPcsc::Reset::Warm);
        const QFuture<QString> request = QtConcurrent::run([&lease] { return outcome(lease->readCredentials()); });
        QTRY_VERIFY(request.isFinished());

        QCOMPARE(request.result(), "CardGone");
        QTRY_COMPARE(m_manager->getConnectedDeviceIds(), connected);
        finishWork();
        QCOMPARE(m_manager->getConnectedDeviceIds(), connected);
    }

    /// After "ykman oath reset". PC/SC only tells that somebody has reset the card, as after every use of ykman.
    void testNoticesNewIdOfKey()
    {
        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        m_key = key;
        connectKey();
        key->resetOath(OTHER_KEY_ID);
        VirtualPcsc::resetCard(READER, VirtualPcsc::Reset::PowerCut);

        m_manager->readCredentials(*m_manager->getDevice(KEY_ID));

        QTRY_COMPARE(m_manager->getConnectedDeviceIds(), QStringList(OTHER_KEY_ID));
        finishWork();
        QCOMPARE(m_manager->getConnectedDeviceIds(), QStringList(OTHER_KEY_ID));
        QCOMPARE(m_disconnected->count(), 1);
    }

    void testKnowsOldNitrokeyAgain_data()
    {
        QTest::addColumn<QString>("reader");
        QTest::addColumn<bool>("getsPin");
        for (const bool getsPin : {false, true}) {
            const char *const pin = getsPin ? ", gets a PIN" : "";
            QTest::addRow("in a USB port%s", pin) << QStringLiteral("Nitrokey Nitrokey 3 [CCID/ICCD Interface] 00 00") << getsPin;
            QTest::addRow("on an NFC reader%s", pin) << NFC_READER << getsPin;
        }
    }

    /// Before firmware 1.5, a Nitrokey has no ID: it makes up another one every time that somebody asks
    void testKnowsOldNitrokeyAgain()
    {
        QFETCH(const QString, reader);
        QFETCH(const bool, getsPin);
        const auto key = std::make_shared<VirtualNitrokey>(KEY_ID, Version(4, 10, 0));
        m_key = key;
        m_key->addAccount({.name = NAME.toUtf8()});
        VirtualPcsc::plugIn(reader, m_key);
        m_manager->startMonitoring();
        QTRY_COMPARE(m_connected->count(), 1);
        const QString deviceId = m_connected->first().first().toString();
        if (getsPin) {
            key->setPin();
        }

        for (int i = 0; i < 2; ++i) {
            m_manager->readCredentials(*m_manager->getDevice(deviceId));
            finishWork();
            QCOMPARE(m_manager->getConnectedDeviceIds(), QStringList(deviceId));
        }
        QCOMPARE(m_manager->getDevice(deviceId)->credentials().size(), 1);
        QCOMPARE(m_disconnected->count(), 0);

        VirtualPcsc::unplug(reader);
        QTRY_COMPARE(m_disconnected->count(), 1);
        VirtualPcsc::plugIn(reader, m_key);
        QTRY_COMPARE(m_connected->count(), 2);
        QCOMPARE(m_connected->last().first().toString(), deviceId);
    }

    /// Somebody lifts the key off the reader too early, so that its answer to one of the first commands gets lost
    void testNeverMistakesOldNitrokey_data()
    {
        QTest::addColumn<int>("lostCommand");
        for (const int command : {1, 2, 3}) {
            QTest::addRow("command %d", command) << command;
        }
    }

    void testNeverMistakesOldNitrokey()
    {
        QFETCH(const int, lostCommand);
        const auto commands = std::make_shared<std::atomic<int>>(0);
        VirtualPcsc::setErrorHook([commands, lostCommand](const QByteArray &) {
            return ++*commands == lostCommand ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS;
        });
        const auto key = std::make_shared<VirtualNitrokey>(KEY_ID, Version(4, 10, 0));
        VirtualPcsc::placeCard(NFC_READER, key);
        m_manager->startMonitoring();
        QTRY_COMPARE_GE(commands->load(), lostCommand);
        finishWork();

        VirtualPcsc::takeCard(NFC_READER);
        VirtualPcsc::placeCard(NFC_READER, key);

        QTRY_COMPARE(m_manager->getConnectedDeviceIds(), QStringList(OLD_NITROKEY_ID));
        for (const QList<QVariant> &connected : std::as_const(*m_connected)) {
            QCOMPARE(connected.first().toString(), OLD_NITROKEY_ID);
        }
    }

    void testWaitsForKeyThatStartsUp()
    {
        m_manager->startMonitoring();
        QTRY_VERIFY(VirtualPcsc::statusCalls() > 0);

        VirtualPcsc::beginPlugIn(READER);
        QTest::qWait(500);
        QVERIFY2(VirtualPcsc::statusCalls() < 5, "Polls the reader");

        VirtualPcsc::plugIn(READER, m_key);
        QTRY_COMPARE(m_connected->count(), 1);
    }

    void testWaitsForOtherApplication()
    {
        VirtualPcsc::setCardsInUse(true);
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTest::qWait(100);
        QCOMPARE(m_connected->count(), 0);

        VirtualPcsc::setCardsInUse(false);

        QTRY_COMPARE(m_connected->count(), 1);
    }

    /// Other applications look at a new key as well, and may reset it when they are done with it
    void testConnectsKeyThatIsResetMeanwhile()
    {
        VirtualPcsc::setConnectHook([connections = std::make_shared<std::atomic<int>>(0)] {
            if (++*connections <= 2) {
                VirtualPcsc::resetCard(READER, VirtualPcsc::Reset::PowerCut);
            }
        });
        VirtualPcsc::plugIn(READER, m_key);

        m_manager->startMonitoring();

        QTRY_COMPARE(m_connected->count(), 1);
    }

    void testIgnoresCardWithoutOathApplication()
    {
        VirtualPcsc::placeCard(READER, std::make_shared<OtherCard>());
        m_manager->startMonitoring();
        QTRY_COMPARE(VirtualPcsc::connections(READER), 1);
        QTRY_COMPARE(VirtualPcsc::openHandles(), 0);

        VirtualPcsc::takeCard(READER);
        VirtualPcsc::placeCard(READER, m_key);

        QTRY_COMPARE(m_connected->count(), 1);
        QCOMPARE(m_manager->getConnectedDeviceIds(), QStringList(KEY_ID));
    }

    /// For example a key in a USB port that somebody also holds to an NFC reader
    void testUsesLatestReaderOfKey()
    {
        connectKey();

        VirtualPcsc::placeCard(OTHER_READER, m_key);
        QTRY_COMPARE(m_connected->count(), 2);
        QCOMPARE(m_disconnected->count(), 1);

        VirtualPcsc::unplug(READER);
        QTest::qWait(100);
        QCOMPARE(m_disconnected->count(), 1);
        QCOMPARE(m_manager->getDevice(KEY_ID)->readerName(), OTHER_READER);
    }

    /// Otherwise the key in the USB port would be missing until somebody plugs it in again
    void testReturnsToOtherReaderOfKey()
    {
        connectKey();
        VirtualPcsc::placeCard(OTHER_READER, m_key);
        QTRY_COMPARE(m_connected->count(), 2);

        VirtualPcsc::takeCard(OTHER_READER);

        QTRY_COMPARE(m_connected->count(), 3);
        QCOMPARE(m_manager->getDevice(KEY_ID)->readerName(), READER);
        QCOMPARE(m_disconnected->count(), 2);
        VirtualPcsc::unplug(READER);
        QTRY_COMPARE(m_disconnected->count(), 3);
        finishWork();
        QCOMPARE(m_manager->getConnectedDeviceIds(), QStringList());
    }

    /// For example while GnuPG keeps the key for itself, or if somebody held it against an NFC reader not quite right
    void testTriesAgainToConnect()
    {
        QElapsedTimer timer;
        QMutex mutex;
        QList<qint64> attempts;
        VirtualPcsc::setErrorHook([&](const QByteArray &) {
            const QMutexLocker locker(&mutex);
            attempts.append(timer.elapsed());
            return attempts.size() <= 2 ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS;
        });
        const auto noErrors = qScopeGuard([] { VirtualPcsc::setErrorHook({}); });
        const LogCapture log;
        timer.start();
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();

        QTRY_COMPARE(m_connected->count(), 1);

        const QMutexLocker locker(&mutex);
        QCOMPARE_GE(attempts.at(1) - attempts.at(0), 950);  // Timers may be a little early
        QCOMPARE_GE(attempts.at(2) - attempts.at(1), 1900);
        QCOMPARE(log.messagesWith("Could not connect").size(), 1);
        QCOMPARE(log.warnings().size(), 1);  // The same again and again would only fill the journal
    }

    /// Searches in KRunner wait for keys that are being connected to. This must not happen again and again.
    void testLooksForKeyOnlyOnce()
    {
        VirtualPcsc::setErrorHook([](const QByteArray &) { return SCARD_E_NOT_TRANSACTED; });
        const auto noErrors = qScopeGuard([] { VirtualPcsc::setErrorHook({}); });
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTRY_COMPARE(VirtualPcsc::connections(READER), 1);
        QTRY_VERIFY(!m_manager->isLookingForKeys());

        HeldCommand connecting;
        QTRY_VERIFY(connecting.isHeld());

        QVERIFY(!m_manager->isLookingForKeys());
    }

    void testTriesAtOnceIfKeyComesBack()
    {
        VirtualPcsc::setErrorHook([](const QByteArray &) { return SCARD_E_NOT_TRANSACTED; });
        const auto noErrors = qScopeGuard([] { VirtualPcsc::setErrorHook({}); });
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTRY_COMPARE(VirtualPcsc::connections(READER), 2);  // so the next pause is longer
        QTRY_COMPARE(VirtualPcsc::openHandles(), 0);

        VirtualPcsc::unplug(READER);
        QTest::qWait(100);
        VirtualPcsc::setErrorHook({});
        VirtualPcsc::plugIn(READER, m_key);

        QVERIFY(QTest::qWaitFor([this] { return m_connected->count() == 1; }, 500));
        QTest::qWait(2100);
        QCOMPARE(m_connected->count(), 1);
    }

    /// They can stay in the reader of a notebook for days
    void testDoesNotTryOtherCardsAgain_data()
    {
        QTest::addColumn<std::shared_ptr<VirtualOathDevice>>("card");
        QTest::newRow("no OATH application") << std::shared_ptr<VirtualOathDevice>(std::make_shared<OtherCard>());
        QTest::newRow("other protocol") << std::shared_ptr<VirtualOathDevice>(std::make_shared<T0Card>());
        QTest::newRow("no ID") << std::shared_ptr<VirtualOathDevice>(std::make_shared<NamelessKey>());
    }

    void testDoesNotTryOtherCardsAgain()
    {
        QFETCH(const std::shared_ptr<VirtualOathDevice>, card);
        VirtualPcsc::placeCard(READER, card);
        m_manager->startMonitoring();
        QTRY_COMPARE(VirtualPcsc::connections(READER), 1);

        QTest::qWait(1200);

        QCOMPARE(VirtualPcsc::connections(READER), 1);
    }

    void testTriesAgainToReadAccounts()
    {
        connectKey();
        OathDevice *const device = m_manager->getDevice(KEY_ID);
        const QSignalSpy states(device, &OathDevice::stateChanged);
        const LogCapture log;
        VirtualPcsc::setErrorHook([attempts = std::make_shared<std::atomic<int>>(0)](const QByteArray &command) {
            return command.startsWith(CALCULATE_ALL) && ++*attempts <= 2 ? SCARD_E_NOT_TRANSACTED : SCARD_S_SUCCESS;
        });
        const auto noErrors = qScopeGuard([] { VirtualPcsc::setErrorHook({}); });
        m_manager->readCredentials(*device);
        QTRY_COMPARE(states.count(), 2);
        QCOMPARE(device->state(), DeviceState::Error);

        QTRY_COMPARE(states.count(), 3);  // Nobody has to know of attempts that fail

        QCOMPARE(device->state(), DeviceState::Ready);
        QCOMPARE(device->credentials().size(), 1);
        QCOMPARE(log.warnings().size(), 1);
    }

    void testWaitsForPasswordInsteadOfTrying()
    {
        const auto key = std::make_shared<VirtualYubiKey>(KEY_ID);
        key->setPassword("password");
        m_key = key;
        connectKey();
        m_manager->readCredentials(*m_manager->getDevice(KEY_ID));
        QTRY_COMPARE(m_manager->getDevice(KEY_ID)->state(), DeviceState::Ready);
        const qsizetype commands = key->commands(0xA4).size();

        QTest::qWait(1200);

        QCOMPARE(key->commands(0xA4).size(), commands);
    }

    void testKeepsDeviceWhileItIsInUse_data()
    {
        QTest::addColumn<QString>("newReader");
        QTest::newRow("same port") << READER;
        QTest::newRow("other port") << OTHER_READER;
    }

    /// Such a lease can last long, for example while KWallet asks the user for its password
    void testKeepsDeviceWhileItIsInUse()
    {
        QFETCH(const QString, newReader);
        connectKey();
        DeviceLease lease = m_manager->acquireDevice(KEY_ID);
        const QPointer<OathDevice> oldDevice = lease.get();

        VirtualPcsc::unplug(READER);
        QTRY_COMPARE(m_disconnected->count(), 1);
        VirtualPcsc::plugIn(newReader, m_key);
        QTRY_COMPARE(m_connected->count(), 2);

        QVERIFY(oldDevice);
        const OathDevice *const newDevice = m_manager->getDevice(KEY_ID);
        QVERIFY(newDevice);
        QVERIFY(newDevice != oldDevice);

        lease = DeviceLease();
        QTRY_VERIFY(!oldDevice);
        QCOMPARE(m_manager->getDevice(KEY_ID), newDevice);
    }

    void testForgetsDeviceInUse()
    {
        connectKey();
        DeviceLease lease = m_manager->acquireDevice(KEY_ID);
        const QPointer<OathDevice> device = lease.get();

        m_manager->forgetDevice(KEY_ID);

        QVERIFY(!m_manager->getDevice(KEY_ID));
        QTest::qWait(50);
        QVERIFY(device);
        lease = DeviceLease();
        QTRY_VERIFY(!device);
        QCOMPARE(m_connected->count(), 1);
    }

    void testConnectsAgain()
    {
        connectKey();
        m_manager->forgetDevice(KEY_ID);

        m_manager->connectAgain(KEY_ID);

        QVERIFY(m_manager->isLookingForKeys());
        QTRY_COMPARE(m_connected->count(), 2);
        QCOMPARE(fetchedCredentials(), QStringList(NAME));
    }

    void testDropsKeyRemovedWhileConnecting()
    {
        HeldCommand connecting(1);
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTRY_VERIFY(connecting.isHeld());

        VirtualPcsc::unplug(READER);
        QTest::qWait(100);
        connecting.letGo();

        finishWork();
        QCOMPARE(m_manager->getConnectedDeviceIds(), QStringList());
    }

    void testConnectsKeyThatCameBackWhileConnecting()
    {
        HeldCommand connecting(1);
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTRY_VERIFY(connecting.isHeld());

        VirtualPcsc::unplug(READER);
        QTest::qWait(100);
        VirtualPcsc::plugIn(READER, m_key);
        QTest::qWait(100);
        connecting.letGo();

        QTRY_COMPARE(m_manager->getConnectedDeviceIds(), QStringList(KEY_ID));
        finishWork();
        QCOMPARE(fetchedCredentials(), QStringList(NAME));
    }

    void testRemovalDoesNotWaitForWork()
    {
        connectKey();
        HeldCommand reading;
        m_manager->readCredentials(*m_manager->getDevice(KEY_ID));
        QTRY_VERIFY(reading.isHeld());
        QElapsedTimer timer;
        timer.start();

        VirtualPcsc::unplug(READER);
        QTRY_COMPARE(m_disconnected->count(), 1);

        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
    }

    /// The old device reads an empty list because its key is gone. That says nothing about the new one.
    void testIgnoresLateResultOfRemovedKey()
    {
        connectKey();
        const QSignalSpy fetched(m_manager.get(), &OathDeviceManager::credentialCacheFetchedForDevice);
        HeldCommand reading;
        m_manager->readCredentials(*m_manager->getDevice(KEY_ID));
        QTRY_VERIFY(reading.isHeld());

        VirtualPcsc::unplug(READER);
        QTRY_COMPARE(m_disconnected->count(), 1);
        VirtualPcsc::plugIn(READER, m_key);
        QTRY_COMPARE(m_connected->count(), 2);
        reading.letGo();

        finishWork();
        QCOMPARE(fetched.count(), 0);
        QCOMPARE(fetchedCredentials(), QStringList(NAME));
    }

    void testIgnoresResultThatComesRightAfterRemoval()
    {
        connectKey();
        const QSignalSpy fetched(m_manager.get(), &OathDeviceManager::credentialCacheFetchedForDevice);
        HeldCommand reading;
        m_manager->readCredentials(*m_manager->getDevice(KEY_ID));
        QTRY_VERIFY(reading.isHeld());

        // While the main thread is busy, first the removal and then the result get into its queue
        QSemaphore noticed;
        connect(m_manager->findChild<CardReaderMonitor *>(), &CardReaderMonitor::cardRemoved,
                this, [&noticed] { noticed.release(); }, Qt::DirectConnection);
        VirtualPcsc::unplug(READER);
        QVERIFY(noticed.tryAcquire(1, 5000));
        reading.letGo();
        PcscWorkerPool::instance().waitForDone();
        QCOMPARE(m_disconnected->count(), 0);

        finishWork();
        QCOMPARE(m_disconnected->count(), 1);
        QCOMPARE(fetched.count(), 0);
    }

    void testWaitsForStartOfCardService()
    {
        VirtualPcsc::setServiceRunning(false);
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTest::qWait(100);

        VirtualPcsc::setServiceRunning(true);

        QTRY_COMPARE(m_connected->count(), 1);
    }

    void testRecoversFromRestartOfCardService()
    {
        connectKey();
        DeviceLease lease = m_manager->acquireDevice(KEY_ID);
        const QPointer<OathDevice> oldDevice = lease.get();

        VirtualPcsc::restartService();

        QTRY_COMPARE(m_disconnected->count(), 1);
        QTRY_COMPARE(m_connected->count(), 2);
        QVERIFY(oldDevice);
        lease = DeviceLease();
        QTRY_VERIFY(!oldDevice);
        QCOMPARE(fetchedCredentials(), QStringList(NAME));
    }

    void testDisconnectsKeyWhenCardServiceStops()
    {
        connectKey();

        VirtualPcsc::setServiceRunning(false);

        QTRY_COMPARE(m_disconnected->count(), 1);
        QCOMPARE(m_manager->getDevice(KEY_ID), nullptr);
    }

    void testConnectsKeyIfCardServiceRestartsWhileConnecting()
    {
        VirtualPcsc::plugIn(READER, m_key);
        HeldCommand identifying;
        m_manager->startMonitoring();
        QTRY_VERIFY(identifying.isHeld());

        int insertions = 0;
        connect(m_manager->findChild<CardReaderMonitor *>(), &CardReaderMonitor::cardInserted,
                this, [&insertions] { ++insertions; });
        VirtualPcsc::restartService();
        QTRY_COMPARE(insertions, 1);
        QCOMPARE(m_connected->count(), 0);
        identifying.letGo();

        QTRY_COMPARE(m_connected->count(), 1);
        QCOMPARE(fetchedCredentials(), QStringList(NAME));
    }

    void testCanBeDestroyedWhileConnecting()
    {
        HeldCommand connecting;
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTRY_VERIFY(connecting.isHeld());
        const std::jthread keyAnswersLater([&connecting] {
            QThread::msleep(100);
            connecting.letGo();
        });

        m_manager.reset();
    }

private:
    void connectKey()
    {
        VirtualPcsc::plugIn(READER, m_key);
        m_manager->startMonitoring();
        QTRY_COMPARE(m_connected->count(), 1);
    }

    /// Lets the workers finish and the manager take notice of their results
    static void finishWork()
    {
        for (int i = 0; i < 2; ++i) {
            PcscWorkerPool::instance().waitForDone();
            QTest::qWait(50);
        }
    }

    QStringList fetchedCredentials()
    {
        m_manager->readCredentials(*m_manager->getDevice(KEY_ID));
        finishWork();
        QStringList names;
        for (const OathCredential &credential : m_manager->getDevice(KEY_ID)->credentials()) {
            names.append(credential.originalName);
        }
        return names;
    }

    std::shared_ptr<VirtualOathDevice> m_key;
    OathSettings m_settings;
    std::unique_ptr<OathDeviceManager> m_manager;
    std::unique_ptr<QSignalSpy> m_connected;
    std::unique_ptr<QSignalSpy> m_disconnected;
};

QTEST_GUILESS_MAIN(TestOathDeviceManager)
#include "test_oath_device_manager.moc"
