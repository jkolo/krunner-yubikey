# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.25)
project(krunner-yubikey VERSION 3.0.1)

set(QT_MIN_VERSION 6.12.0)
set(KF_MIN_VERSION 6.33.0)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(ECMDeprecationSettings)
include(ECMFindQmlModule)
include(ECMSetupVersion)
include(FeatureSummary)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS
    Concurrent
    Core
    DBus
    Gui
    Qml
    Sql
    Widgets
)
find_package(KF6 ${KF_MIN_VERSION} REQUIRED COMPONENTS
    Config
    CoreAddons
    GuiAddons
    I18n
    KCMUtils
    Notifications
    Wallet
    WidgetsAddons
    WindowSystem
)
ecm_find_qmlmodule(org.kde.kcmutils REQUIRED)
ecm_find_qmlmodule(org.kde.ki18n REQUIRED)
ecm_find_qmlmodule(org.kde.kirigami REQUIRED)
find_package(ZXing REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PCSCLITE REQUIRED IMPORTED_TARGET libpcsclite)

# What was deprecated up to these versions is not declared at all, so using it does not compile
ecm_set_disabled_deprecation_versions(QT ${QT_MIN_VERSION} KF ${KF_MIN_VERSION})
# The same for what Qt only discourages. Raise it together with QT_MIN_VERSION.
add_compile_definitions(QT_ENABLE_STRICT_MODE_UP_TO=0x060C00)

add_compile_options(-Wshadow)

option(ENABLE_CLANG_TIDY "Check the sources with clang-tidy while they are compiled" OFF)
if(ENABLE_CLANG_TIDY)
    find_program(CLANG_TIDY_EXE NAMES clang-tidy REQUIRED)
    set(CMAKE_CXX_CLANG_TIDY ${CLANG_TIDY_EXE})
endif()

option(ENABLE_COVERAGE "Record which lines the tests run" OFF)
if(ENABLE_COVERAGE)
    add_compile_options(--coverage)
    add_link_options(--coverage)
endif()

# scripts/generate-icon-sizes.sh makes them from the pictures in icons/source
install(DIRECTORY icons/hicolor DESTINATION ${KDE_INSTALL_ICONDIR})

add_subdirectory(src)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
ki18n_install(po)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
