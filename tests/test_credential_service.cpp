/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>
#include <QSignalSpy>

#include "daemon/actions/notifier.h"
#include "daemon/services/code_calculation.h"
#include "daemon/services/credential_service.h"
#include "mocks/mock_oath_device_manager.h"
#include "mocks/mock_oath_device.h"
#include "mocks/mock_oath_database.h"
#include "shared/config/live_settings.h"
#include "fixtures/test_credential_fixture.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

/**
 * @brief Test suite for CredentialService
 *
 * Tests the accounts of connected and other keys, the codes, and what adding and deleting accounts tells the others.
 */
class TestCredentialService : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        qDebug() << "\n========================================";
        qDebug() << "Test: CredentialService";
        qDebug() << "========================================";
    }

    void init()
    {
        // Create fresh mocks for each test
        m_database = new MockOathDatabase(this);
        m_config = new LiveSettings(this);
        m_deviceManager = new MockOathDeviceManager(this);

        m_notifier = new Notifier(*m_config, this);
        m_service = new CredentialService(m_deviceManager, m_database, m_config, m_notifier, this);

        // Initialize database
        m_database->initialize();
    }

    void cleanup()
    {
        // Clean up after each test
        delete m_service;
        m_service = nullptr;

        delete m_notifier;
        m_notifier = nullptr;

        delete m_deviceManager;
        m_deviceManager = nullptr;

        delete m_config;
        m_config = nullptr;

        delete m_database;
        m_database = nullptr;
    }

    // ========== Test Cases ==========

    void testGetCredentialsConnectedDevice()
    {
        qDebug() << "\n--- Test: getCredentials() from connected device ---";

        // Setup: Create connected mock device with credentials
        const QString deviceId = QStringLiteral("1234567890ABCDEF");
        auto *mockDevice = new MockOathDevice(deviceId, this);

        auto credentials = QList<OathCredential>{
            TestCredentialFixture::createCredentialForDevice(deviceId, QStringLiteral("GitHub:user")),
            TestCredentialFixture::createCredentialForDevice(deviceId, QStringLiteral("Google:user@example.com"))
        };
        mockDevice->setCredentials(credentials);

        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        QVERIFY(mockManager != nullptr);
        mockManager->addDevice(mockDevice);

        mockDevice->setState(DeviceState::Ready);

        // Act: Get credentials from specific device
        auto result = m_service->getCredentials(deviceId);

        // Assert: Return live credentials from device
        QCOMPARE(result.size(), 2);
        QCOMPARE(result[0].originalName, QStringLiteral("GitHub:user"));
        QCOMPARE(result[1].originalName, QStringLiteral("Google:user@example.com"));

        qDebug() << "✓ Live credentials returned from connected device";
    }

    void testGetCredentialsOfflineDeviceCacheEnabled()
    {
        qDebug() << "\n--- Test: getCredentials() from offline device (cache enabled) ---";

        // Setup: Device offline but credentials cached in database
        const QString deviceId = QStringLiteral("FEDCBA0987654321");

        // Enable cache
        m_config->setEnableCredentialsCache(true);

        // Add device to database
        m_database->addDevice(deviceId, QStringLiteral("YubiKey 5 Nano"), false);

        // Add cached credentials to database
        auto cachedCredentials = QList<OathCredential>{
            TestCredentialFixture::createCredentialForDevice(deviceId, QStringLiteral("GitHub:offline")),
            TestCredentialFixture::createCredentialForDevice(deviceId, QStringLiteral("AWS:offline@example.com"))
        };

        for (const auto &cred : cachedCredentials) {
            m_database->addOrUpdateCredential(cred);
        }

        // Act: Get credentials from offline device
        auto result = m_service->getCredentials(deviceId);

        // Assert: Return cached credentials
        QCOMPARE(result.size(), 2);
        // Check both credentials are present (order may vary)
        QStringList names = {result[0].originalName, result[1].originalName};
        QVERIFY(names.contains(QStringLiteral("GitHub:offline")));
        QVERIFY(names.contains(QStringLiteral("AWS:offline@example.com")));

        qDebug() << "✓ Cached credentials returned for offline device";
    }

    void testGetCredentialsOfflineDeviceCacheDisabled()
    {
        qDebug() << "\n--- Test: getCredentials() from offline device (cache disabled) ---";

        // Setup: Device offline, cache disabled
        const QString deviceId = QStringLiteral("FEDCBA0987654321");

        // Disable cache
        m_config->setEnableCredentialsCache(false);

        // Add device to database
        m_database->addDevice(deviceId, QStringLiteral("YubiKey 5 Nano"), false);

        // Add cached credentials to database (but cache is disabled)
        auto cachedCredentials = QList<OathCredential>{
            TestCredentialFixture::createCredentialForDevice(deviceId, QStringLiteral("GitHub:offline"))
        };

        for (const auto &cred : cachedCredentials) {
            m_database->addOrUpdateCredential(cred);
        }

        // Act: Get credentials from offline device
        auto result = m_service->getCredentials(deviceId);

        // Assert: Return empty list (cache disabled)
        QCOMPARE(result.size(), 0);

        qDebug() << "✓ Empty list returned when cache disabled";
    }

    void testGetCredentialsAllDevices()
    {
        qDebug() << "\n--- Test: getCredentials() from all connected devices ---";

        // Enable cache
        m_config->setEnableCredentialsCache(true);

        // Setup: Two connected devices with credentials
        const QString device1Id = QStringLiteral("1111111111111111");
        auto *device1 = new MockOathDevice(device1Id, this);
        device1->setCredentials(QList<OathCredential>{
            TestCredentialFixture::createCredentialForDevice(device1Id, QStringLiteral("GitHub:dev1"))
        });

        const QString device2Id = QStringLiteral("2222222222222222");
        auto *device2 = new MockOathDevice(device2Id, this);
        device2->setCredentials(QList<OathCredential>{
            TestCredentialFixture::createCredentialForDevice(device2Id, QStringLiteral("AWS:dev2"))
        });

        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        mockManager->addDevice(device1);
        mockManager->addDevice(device2);
        device1->setState(DeviceState::Ready);
        device2->setState(DeviceState::Ready);

        // Add devices to database
        m_database->addDevice(device1Id, QStringLiteral("Device 1"), false);
        m_database->addDevice(device2Id, QStringLiteral("Device 2"), false);

        // Act: Get credentials from all connected devices
        auto result = m_service->getCredentials();

        // Assert: Return credentials from all connected devices
        QCOMPARE(result.size(), 2);

        // Find credentials by name
        bool foundDev1 = false;
        bool foundDev2 = false;
        for (const auto &cred : result) {
            if (cred.originalName == QStringLiteral("GitHub:dev1")) {
                foundDev1 = true;
            } else if (cred.originalName == QStringLiteral("AWS:dev2")) {
                foundDev2 = true;
            }
        }

        QVERIFY(foundDev1);
        QVERIFY(foundDev2);

        qDebug() << "✓ All credentials returned from both connected devices";
    }

    void testUsesCacheUntilKeyIsRead_data()
    {
        QTest::addColumn<bool>("isRead");
        QTest::addColumn<QStringList>("names");
        QTest::newRow("not read yet") << false << QStringList(QStringLiteral("GitHub:cached"));
        QTest::newRow("read, but empty") << true << QStringList();
    }

    void testUsesCacheUntilKeyIsRead()
    {
        QFETCH(const bool, isRead);
        QFETCH(const QStringList, names);
        m_config->setEnableCredentialsCache(true);
        auto *const device = new MockOathDevice(DEVICE_ID, this);
        m_deviceManager->addDevice(device);
        m_database->addDevice(DEVICE_ID, QStringLiteral("Test Device"), false);
        m_database->addOrUpdateCredential(
            TestCredentialFixture::createCredentialForDevice(DEVICE_ID, QStringLiteral("GitHub:cached")));
        if (isRead) {
            device->setCredentials({});
        }

        QStringList found;
        for (const OathCredential &credential : m_service->getCredentials(DEVICE_ID)) {
            found.append(credential.originalName);
        }

        QCOMPARE(found, names);
    }

    void testGenerateCode()
    {
        connectDevice()->setCodeResult(GenerateCodeResult{.code = QStringLiteral("123456"), .validUntil = 1797961380});

        const OathResult<GenerateCodeResult> code = calculateCode(DEVICE_ID);

        QVERIFY(code);
        QCOMPARE(code->code, "123456");
        QCOMPARE(code->validUntil, 1797961380LL);  // Only the device knows for which moment it has asked
    }

    void testGenerateCodeFails_data()
    {
        QTest::addColumn<QString>("deviceId");
        QTest::addColumn<OathError>("error");
        QTest::newRow("device not connected") << "FEDCBA0987654321" << OathError{.kind = OathError::Kind::CardGone};
        QTest::newRow("error of the device") << DEVICE_ID << OathError{.kind = OathError::Kind::Pcsc, .code = 0x8010002F};
    }

    void testGenerateCodeFails()
    {
        QFETCH(const QString, deviceId);
        QFETCH(const OathError, error);
        connectDevice()->setCodeResult(std::unexpected(OathError{.kind = OathError::Kind::Pcsc, .code = 0x8010002F}));

        const OathResult<GenerateCodeResult> code = calculateCode(deviceId);

        QVERIFY(!code);
        QCOMPARE(code.error(), error);
    }

    void testAddCredentialAutomatic()
    {
        qDebug() << "\n--- Test: addCredential() automatic mode (no dialog) ---";

        // Setup: Create connected mock device
        const QString deviceId = QStringLiteral("1234567890ABCDEF");
        auto *mockDevice = new MockOathDevice(deviceId, this);
        mockDevice->setCredentials(QList<OathCredential>());  // Empty initially

        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        mockManager->addDevice(mockDevice);
        mockDevice->setState(DeviceState::Ready);

        // Act: Add credential with all parameters (automatic mode)
        auto result = m_service->addCredential(
            deviceId,
            QStringLiteral("GitHub:newuser"),
            QStringLiteral("JBSWY3DPEHPK3PXP"),  // Base32 secret
            QStringLiteral("TOTP"),
            QStringLiteral("SHA1"),
            6,    // digits
            30,   // period
            0,    // counter
            false // requireTouch
        );

        // Assert: Success result
        QCOMPARE(result.status, QStringLiteral("Success"));
        QCOMPARE(result.message, QStringLiteral("GitHub:newuser"));

        qDebug() << "✓ Credential added successfully in automatic mode";
    }

    void testAddCredentialDuplicate()
    {
        qDebug() << "\n--- Test: addCredential() duplicate credential ---";

        // Setup: Create connected mock device with existing credential
        const QString deviceId = QStringLiteral("1234567890ABCDEF");
        auto *mockDevice = new MockOathDevice(deviceId, this);

        auto existingCredentials = QList<OathCredential>{
            TestCredentialFixture::createCredentialForDevice(deviceId, QStringLiteral("GitHub:user"))
        };
        mockDevice->setCredentials(existingCredentials);

        // Mock addCredential() to fail with duplicate error
        mockDevice->setAddResult(std::unexpected(OathError{.kind = OathError::Kind::AlreadyExists}));

        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        mockManager->addDevice(mockDevice);
        mockDevice->setState(DeviceState::Ready);

        // Act: Try to add duplicate credential
        auto result = m_service->addCredential(
            deviceId,
            QStringLiteral("GitHub:user"),  // Same name
            QStringLiteral("JBSWY3DPEHPK3PXP"),
            QStringLiteral("TOTP"),
            QStringLiteral("SHA1"),
            6, 30, 0, false
        );

        // Assert: Error result
        QCOMPARE(result.status, QStringLiteral("Error"));
        QCOMPARE(result.message, QStringLiteral("Credential with this name already exists on the device"));

        qDebug() << "✓ Duplicate credential rejected";
    }

    void testDeleteCredential()
    {
        connectDevice();
        QSignalSpy deleted(m_service, &CredentialService::credentialDeleted);
        QSignalSpy updated(m_service, &CredentialService::credentialsUpdated);

        m_service->deleteCredentialAsync(DEVICE_ID, "GitHub:user");

        QTRY_COMPARE(updated.count(), 1);
        QCOMPARE(updated.first(), QVariantList({DEVICE_ID}));
        QCOMPARE(deleted.count(), 1);
        QCOMPARE(deleted.first(), QVariantList({DEVICE_ID, "GitHub:user", true, QString()}));
    }

    void testDeleteCredentialFails_data()
    {
        QTest::addColumn<QString>("deviceId");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("error");
        QTest::newRow("device not connected") << "FEDCBA0987654321" << "GitHub:user" << "Device not found";
        QTest::newRow("error of the device") << DEVICE_ID << "GitHub:user" << "Credential not found on the device";
        QTest::newRow("no name") << DEVICE_ID << "" << "Credential name cannot be empty";
    }

    void testDeleteCredentialFails()
    {
        QFETCH(const QString, deviceId);
        QFETCH(const QString, name);
        QFETCH(const QString, error);
        connectDevice()->setDeleteResult(std::unexpected(OathError{.kind = OathError::Kind::NoSuchCredential}));
        QSignalSpy deleted(m_service, &CredentialService::credentialDeleted);
        QSignalSpy updated(m_service, &CredentialService::credentialsUpdated);

        m_service->deleteCredentialAsync(deviceId, name);

        QTRY_COMPARE(deleted.count(), 1);
        QCOMPARE(deleted.first(), QVariantList({deviceId, name, false, error}));
        QCOMPARE(updated.count(), 0);
    }

private:
    static inline const QString DEVICE_ID = QStringLiteral("1234567890ABCDEF");

    /// Calculates a code of the account "GitHub:user"
    OathResult<GenerateCodeResult> calculateCode(const QString &deviceId)
    {
        const std::shared_ptr<CodeCalculation> calculation = m_service->calculateCode(deviceId, "GitHub:user");
        QSignalSpy finished(calculation.get(), &CodeCalculation::finished);
        if (!finished.wait()) {
            return std::unexpected(OathError{.kind = OathError::Kind::Cancelled});
        }
        return finished.first().first().value<OathResult<GenerateCodeResult>>();
    }

    /// Returns a device with the account "GitHub:user"
    MockOathDevice *connectDevice()
    {
        MockOathDevice *const device = m_deviceManager->createTestDevice(
            DEVICE_ID, {TestCredentialFixture::createCredentialForDevice(DEVICE_ID, "GitHub:user")});
        device->setState(DeviceState::Ready);
        return device;
    }

    CredentialService *m_service = nullptr;
    MockOathDeviceManager *m_deviceManager = nullptr;
    MockOathDatabase *m_database = nullptr;
    LiveSettings *m_config = nullptr;
    Notifier *m_notifier = nullptr;
};

QTEST_GUILESS_MAIN(TestCredentialService)
#include "test_credential_service.moc"
