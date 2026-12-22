# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-2.0-or-later

# What the daemon, the runner and the settings module have in common
add_library(yubikey_oath_shared STATIC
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
set_target_properties(yubikey_oath_shared PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(yubikey_oath_shared PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(yubikey_oath_shared PUBLIC Qt6::DBus KF6::I18n)

add_subdirectory(dbus)
