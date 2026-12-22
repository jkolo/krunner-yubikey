# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-2.0-or-later

# Client side of the D-Bus interfaces of the daemon
add_library(yubikey_dbus_client STATIC
    oath_credential_proxy.cpp
    oath_device_proxy.cpp
    oath_device_session_proxy.cpp
    oath_manager_proxy.cpp
)
set_target_properties(yubikey_dbus_client PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(yubikey_dbus_client PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(yubikey_dbus_client PUBLIC yubikey_oath_shared)
