/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KCModule>
#include <KCModuleLoader>
#include <KLocalizedString>
#include <KPluginMetaData>

#include <QFile>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <clocale>

#include "fakes/old_daemon.h"
#include "helpers/private_session.h"

/**
 * @brief Tests the texts of our settings module, which System Settings and KRunner load into their own processes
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
        qputenv("QT_QUICK_BACKEND", "software");
        qputenv("QT_QUICK_CONTROLS_STYLE", "org.kde.desktop");
    }

private Q_SLOTS:
    void initTestCase()
    {
        KLocalizedString::setApplicationDomain("host");
        KLocalizedString::addDomainLocaleDir("yubikey_oath", QStringLiteral(LOCALE_DIR));
        KLocalizedString::setLanguages({QStringLiteral("pl")});
        QVERIFY(m_session.start());
    }

    /// Or else the program that loads them finds its own texts no longer
    void cleanup() { QCOMPARE(KLocalizedString::applicationDomain(), "host"); }

    void testSettings()
    {
        QVERIFY(m_session.offer<OldDaemon>());
        const auto end = qScopeGuard(&OldDaemon::stop);
        QWidget window;

        KCModule *const module = KCModuleLoader::loadModule(KPluginMetaData(QStringLiteral(SETTINGS)), &window);

        QCOMPARE(setlocale(LC_MESSAGES, nullptr), "en_US.UTF-8");
        const auto *const view = module->widget()->findChild<QQuickWidget *>();
        QVERIFY(view);
        QTRY_VERIFY(contains(view->rootObject(), "Pokazuj powiadomienia systemowe"));
        QVERIFY(contains(view->rootObject(), "Klucze"));
        QTRY_VERIFY(contains(view->rootObject(), "Podłączone"));  // from the C++ part of the module
    }

private:
    [[nodiscard]] static bool contains(const QQuickItem *parent, const QString &text)
    {
        return std::ranges::any_of(parent->childItems(), [&text](const QQuickItem *child) {
            return child->property("text") == text || contains(child, text);
        });
    }

    PrivateSession m_session;
};

QTEST_MAIN(TestTranslations)
#include "test_translations.moc"
