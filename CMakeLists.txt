# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-2.0-or-later

cmake_minimum_required(VERSION 3.25)
project(krunner-yubikey VERSION 2.6.0)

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
include(FeatureSummary)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS
    Concurrent
    Core
    DBus
    Gui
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
    Runner
    Wallet
    WidgetsAddons
)
find_package(ZXing REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PCSCLITE REQUIRED IMPORTED_TARGET libpcsclite)
pkg_check_modules(LIBPORTAL_QT6 REQUIRED IMPORTED_TARGET libportal-qt6)
pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11)

# What was deprecated up to these versions is not declared at all, so using it does not compile
ecm_set_disabled_deprecation_versions(QT ${QT_MIN_VERSION} KF ${KF_MIN_VERSION})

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

# Icons in all sizes, made from the pictures in src/shared/resources
option(CI_BUILD "Do not generate the icons" OFF)
if(NOT CI_BUILD)
    add_custom_target(generate-icons ALL
        COMMAND ${CMAKE_COMMAND} -E env CMAKE_BINARY_DIR=${CMAKE_BINARY_DIR}
                ${CMAKE_SOURCE_DIR}/scripts/generate-icon-sizes.sh
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Generating hicolor theme icons from source files"
        VERBATIM
    )
endif()
foreach(SIZE 16 22 32 48 64 128 256)
    install(DIRECTORY ${CMAKE_BINARY_DIR}/generated-icons/hicolor/${SIZE}x${SIZE}/
            DESTINATION ${KDE_INSTALL_FULL_ICONDIR}/hicolor/${SIZE}x${SIZE}
            FILES_MATCHING PATTERN "*.png")
endforeach()
install(FILES ${CMAKE_BINARY_DIR}/generated-icons/hicolor/scalable/devices/yubikey-oath.svg
        DESTINATION ${KDE_INSTALL_FULL_ICONDIR}/hicolor/scalable/devices)

add_subdirectory(src)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
ki18n_install(po)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
