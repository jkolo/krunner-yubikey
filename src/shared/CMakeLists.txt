# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# What the daemon, the runner and the settings module have in common
add_library(yubikey_oath_shared STATIC
    config/live_settings.cpp
    formatting/credential_formatter.cpp
    types/device_brand.cpp
    types/device_capabilities.cpp
    types/device_model.cpp
    types/device_state.cpp
    types/oath_credential.cpp
    types/yubikey_model.cpp
    types/yubikey_value_types.cpp
    utils/credential_finder.cpp
    utils/version.cpp
    utils/yubikey_icon_resolver.cpp
)
kconfig_target_kcfg_file(yubikey_oath_shared
    FILE ${CMAKE_CURRENT_SOURCE_DIR}/config/oath_settings.kcfg
    CLASS_NAME OathSettings
    NAME_SPACE YubiKeyOath::Shared
    INHERITS KCoreConfigSkeleton
    PARENT_IN_CONSTRUCTOR
    MUTATORS
    GENERATE_PROPERTIES
    GENERATE_MOC
)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/oath_settings.cpp PROPERTIES SKIP_LINTING ON)
set_target_properties(yubikey_oath_shared PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(yubikey_oath_shared PUBLIC
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src
)
target_link_libraries(yubikey_oath_shared
    PUBLIC
        KF6::ConfigCore
        KF6::I18n
        Qt6::DBus
    PRIVATE
        KF6::CoreAddons
)

install(FILES config/oath_settings.kcfg DESTINATION ${KDE_INSTALL_KCFGDIR} RENAME yubikey_oath.kcfg)

add_subdirectory(dbus)
