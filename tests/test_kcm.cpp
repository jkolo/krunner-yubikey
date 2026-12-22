/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KCModule>
#include <KPluginFactory>
#include <KPluginMetaData>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTest>
#include <QWidget>

#include <memory>

/// The settings module, loaded like System Settings does it
class TestKcm : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        const QDir directory(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
        m_file = directory.filePath("yubikey-oathrc");
        QFile::remove(m_file);
    }

    void cleanup()
    {
        m_module.reset();
        m_window.reset();
    }

    void testShowsDefaults()
    {
        openWindow();

        QCOMPARE(shownSettings(), DEFAULTS);
        QVERIFY(!widget("showDeviceNameOnlyWhenMultiple")->isEnabled());
        QVERIFY(!widget("deviceReconnectTimeout")->isEnabled());
        QVERIFY(!m_module->needsSave());
    }

    /// The file is one that version 2.6.0 has written
    void testShowsSettings()
    {
        writeFile("[General]\n"
                  "DeviceReconnectTimeout=120\n"
                  "EnableCredentialsCache=true\n"
                  "NotificationExtraTime=20\n"
                  "PrimaryAction=type\n"
                  "ShowCode=true\n"
                  "ShowDeviceName=true\n"
                  "ShowDeviceNameOnlyWhenMultiple=false\n"
                  "ShowNotifications=false\n"
                  "ShowUsername=false\n"
                  "TouchTimeout=30\n");

        openWindow();

        QCOMPARE(shownSettings(), CHANGED);
        QVERIFY(!m_module->needsSave());
    }

    void testSavesSettings()
    {
        openWindow();

        for (const auto &[name, value] : CHANGED.asKeyValueRange()) {
            show(name, value);
        }
        QVERIFY(m_module->needsSave());
        m_module->save();

        QVERIFY(!m_module->needsSave());
        const QSettings file(m_file, QSettings::IniFormat);
        const auto saved = [&file](const char *key) { return file.value(QLatin1String(key)).toString(); };
        // KConfig writes the group "General" like every other, QSettings reads it as the one without a name
        QCOMPARE(saved("DeviceReconnectTimeout"), "120");
        QCOMPARE(saved("EnableCredentialsCache"), "true");
        QCOMPARE(saved("NotificationExtraTime"), "20");
        QCOMPARE(saved("PrimaryAction"), "type");
        QCOMPARE(saved("ShowCode"), "true");
        QCOMPARE(saved("ShowDeviceName"), "true");
        QCOMPARE(saved("ShowDeviceNameOnlyWhenMultiple"), "false");
        QCOMPARE(saved("ShowNotifications"), "false");
        QCOMPARE(saved("ShowUsername"), "false");
        QCOMPARE(saved("TouchTimeout"), "30");
    }

    void testOffersOptionsOnlyIfTheyMatter()
    {
        writeFile("[General]\nShowDeviceName=true\n");
        openWindow();
        QVERIFY(widget("showDeviceNameOnlyWhenMultiple")->isEnabled());
        QVERIFY(!widget("deviceReconnectTimeout")->isEnabled());

        show("showDeviceName", false);
        show("enableCredentialsCache", true);

        QVERIFY(!widget("showDeviceNameOnlyWhenMultiple")->isEnabled());
        QVERIFY(widget("deviceReconnectTimeout")->isEnabled());

        m_module->defaults();

        QVERIFY(!widget("showDeviceNameOnlyWhenMultiple")->isEnabled());
        QVERIFY(!widget("deviceReconnectTimeout")->isEnabled());
    }

    void testGoesBackToDefaults()
    {
        writeFile("[General]\nPrimaryAction=type\nShowUsername=false\nTouchTimeout=30\n");
        openWindow();

        m_module->defaults();

        QCOMPARE(shownSettings(), DEFAULTS);
        QTRY_VERIFY(m_module->needsSave());
    }

private:
    static inline const QVariantMap DEFAULTS{
        {"deviceReconnectTimeout", 30}, {"enableCredentialsCache", false}, {"notificationExtraTime", 15},
        {"primaryAction", 0},           {"showCode", false},               {"showDeviceName", false},
        {"showDeviceNameOnlyWhenMultiple", true}, {"showNotifications", true}, {"showUsername", true},
        {"touchTimeout", 10},
    };
    static inline const QVariantMap CHANGED{
        {"deviceReconnectTimeout", 120}, {"enableCredentialsCache", true}, {"notificationExtraTime", 20},
        {"primaryAction", 1},            {"showCode", true},               {"showDeviceName", true},
        {"showDeviceNameOnlyWhenMultiple", false}, {"showNotifications", false}, {"showUsername", false},
        {"touchTimeout", 30},
    };

    void writeFile(const QByteArray &text) const
    {
        QFile file(m_file);
        QVERIFY(file.open(QFile::WriteOnly));
        file.write(text);
    }

    void openWindow()
    {
        m_window = std::make_unique<QWidget>();
        const auto module = KPluginFactory::instantiatePlugin<KCModule>(KPluginMetaData(QStringLiteral(KCM_FILE)), m_window.get());
        QVERIFY2(module, qPrintable(module.errorString));
        m_module.reset(module.plugin);
        m_module->load();
    }

    [[nodiscard]] QWidget *widget(const QString &setting) const
    {
        return m_module->widget()->findChild<QWidget *>("kcfg_" + setting);
    }

    [[nodiscard]] QVariantMap shownSettings() const
    {
        QVariantMap settings;
        for (const QString &name : DEFAULTS.keys()) {
            if (const auto *const box = qobject_cast<QCheckBox *>(widget(name))) {
                settings.insert(name, box->isChecked());
            } else if (const auto *const number = qobject_cast<QSpinBox *>(widget(name))) {
                settings.insert(name, number->value());
            } else if (const auto *const list = qobject_cast<QComboBox *>(widget(name))) {
                settings.insert(name, list->currentIndex());
            }
        }
        return settings;
    }

    void show(const QString &setting, const QVariant &value) const
    {
        if (auto *const box = qobject_cast<QCheckBox *>(widget(setting))) {
            box->setChecked(value.toBool());
        } else if (auto *const number = qobject_cast<QSpinBox *>(widget(setting))) {
            number->setValue(value.toInt());
        } else if (auto *const list = qobject_cast<QComboBox *>(widget(setting))) {
            list->setCurrentIndex(value.toInt());
        }
    }

    QString m_file;
    std::unique_ptr<QWidget> m_window;
    std::unique_ptr<KCModule> m_module;
};

QTEST_MAIN(TestKcm)

#include "test_kcm.moc"
