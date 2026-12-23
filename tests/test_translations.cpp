/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KCModule>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KRunner/AbstractRunner>

#include <QCheckBox>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <clocale>

/**
 * @brief Tests the texts of our plugins, which KRunner and System Settings load into their own processes
 */
class TestTranslations : public QObject
{
    Q_OBJECT

public:
    /**
     * gettext does not translate anything in the locales C and C.UTF-8, and not every system has another one. This
     * gives another name to C.UTF-8. The language comes from setLanguages().
     */
    static void initMain()
    {
        static const QTemporaryDir locales;
        QFile::link(QStringLiteral("/usr/lib/locale/C.utf8"), locales.filePath(QStringLiteral("en_US.UTF-8")));
        qputenv("LOCPATH", QFile::encodeName(locales.path()));
        qputenv("LC_ALL", "en_US.UTF-8");
    }

private Q_SLOTS:
    void initTestCase()
    {
        KLocalizedString::setApplicationDomain("host");
        KLocalizedString::addDomainLocaleDir("yubikey_oath", QStringLiteral(LOCALE_DIR));
        KLocalizedString::setLanguages({QStringLiteral("pl")});
    }

    /// Or else the program that loads them finds its own texts no longer
    void cleanup() { QCOMPARE(KLocalizedString::applicationDomain(), "host"); }

    void testRunner()
    {
        const auto runner = KPluginFactory::instantiatePlugin<KRunner::AbstractRunner>(KPluginMetaData(QStringLiteral(RUNNER)), this);

        QVERIFY2(runner, qPrintable(runner.errorString));
    }

    void testSettings()
    {
        QWidget window;

        const auto module = KPluginFactory::instantiatePlugin<KCModule>(KPluginMetaData(QStringLiteral(SETTINGS)), &window);

        QVERIFY2(module, qPrintable(module.errorString));
        QCOMPARE(setlocale(LC_MESSAGES, nullptr), "en_US.UTF-8");
        const QList<QCheckBox *> options = module.plugin->widget()->findChildren<QCheckBox *>();
        QVERIFY(std::ranges::contains(options, QStringLiteral("Pokazuj powiadomienia systemowe"), &QCheckBox::text));
    }
};

QTEST_MAIN(TestTranslations)
#include "test_translations.moc"
