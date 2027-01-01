# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-3.0-or-later

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Network Test)
include(ECMAddTests)

# Tests may be written less strictly than the program
set(CMAKE_CXX_CLANG_TIDY "")
add_compile_options(-UQT_NO_CAST_FROM_ASCII)
include_directories(${CMAKE_CURRENT_SOURCE_DIR})

# Object files, so every test contains all of them: no test uses the session of whoever starts it, and the PC/SC functions
# know nothing but emulated keys in virtual card readers.
add_library(test_environment OBJECT
    helpers/isolation.cpp
    mocks/virtual_nitrokey.cpp
    mocks/virtual_oath_device.cpp
    mocks/virtual_pcsc.cpp
    mocks/virtual_yubikey.cpp
)
target_link_libraries(test_environment PUBLIC yubikey_oath_core)
set_source_files_properties(helpers/isolation.cpp PROPERTIES COMPILE_DEFINITIONS TEST_DATA="${CMAKE_CURRENT_BINARY_DIR}/data")
configure_file(${CMAKE_SOURCE_DIR}/src/daemon/krunner_yubikey.notifyrc data/knotifications6/krunner_yubikey.notifyrc COPYONLY)

add_library(test_mocks STATIC
    mocks/fake_modifier_keys.h
    mocks/mock_oath_database.cpp
    mocks/mock_oath_device.cpp
    mocks/mock_oath_device_manager.cpp
    mocks/mock_secret_storage.cpp
)
target_link_libraries(test_mocks PUBLIC yubikey_oath_core)

# Other services that the daemon uses over D-Bus
add_library(test_fakes STATIC
    fakes/fake_kwin.cpp
    fakes/fake_notifications.h
    fakes/fake_portal.cpp
    fakes/fake_wallet.h
)
target_link_libraries(test_fakes PUBLIC Qt6::DBus Qt6::Gui PRIVATE ZXing::ZXing)
set_source_files_properties(fakes/fake_kwin.cpp PROPERTIES COMPILE_OPTIONS -fexceptions)

# Base class for tests of the whole daemon
add_library(daemon_test STATIC helpers/daemon_test.cpp)
target_link_libraries(daemon_test PUBLIC yubikey_oath_core test_fakes Qt6::Test)

ecm_add_tests(
    test_apdu.cpp
    test_base32.cpp
    test_credential_finder.cpp
    test_credential_formatter.cpp
    test_credential_id_encoder.cpp
    test_credential_service.cpp
    test_device_details.cpp
    test_device_lifecycle_service.cpp
    test_device_model.cpp
    test_flexible_display_strategy.cpp
    test_match_provider.cpp
    test_modifier_keys.cpp
    test_oath_database.cpp
    test_oath_device.cpp
    test_oath_device_manager.cpp
    test_oath_protocol.cpp
    test_otpauth_uri_parser.cpp
    test_password_derivation.cpp
    test_password_service.cpp
    test_pcsc_worker_pool.cpp
    test_secure_logging.cpp
    test_secure_memory.cpp
    test_settings.cpp
    test_version.cpp
    test_virtual_key.cpp
    LINK_LIBRARIES test_environment test_mocks Qt6::Test
)

ecm_add_test(test_clipboard_manager.cpp
    LINK_LIBRARIES test_environment KF6::GuiAddons Qt6::Test
)

ecm_add_tests(
    test_actions.cpp
    test_add_credential.cpp
    test_key_dialogs.cpp
    test_key_models.cpp
    test_notifier.cpp
    test_oath_dbus_service.cpp
    test_password.cpp
    test_portal_keyboard.cpp
    test_runner_service.cpp
    test_secret_storage.cpp
    test_typing.cpp
    LINK_LIBRARIES test_environment daemon_test test_mocks
)

# The finished daemon in a process of its own, with this module instead of pcscd
add_library(fake_pcsc MODULE
    fakes/fake_pcsc.cpp
    mocks/virtual_oath_device.cpp
    mocks/virtual_pcsc.cpp
    mocks/virtual_yubikey.cpp
)
target_include_directories(fake_pcsc PRIVATE ${PCSCLITE_INCLUDE_DIRS})
target_link_libraries(fake_pcsc PRIVATE yubikey_oath_shared)
set_target_properties(fake_pcsc PROPERTIES CXX_VISIBILITY_PRESET default)

add_library(daemon_process STATIC helpers/daemon_process.cpp)
target_compile_definitions(daemon_process PRIVATE
    DAEMON="$<TARGET_FILE:yubikey-oath-daemon>"
    FAKE_PCSC="$<TARGET_FILE:fake_pcsc>"
)
target_link_libraries(daemon_process PUBLIC yubikey_oath_shared Qt6::Test)
add_dependencies(daemon_process yubikey-oath-daemon fake_pcsc)

ecm_add_test(test_daemon_process.cpp
    LINK_LIBRARIES test_environment daemon_process test_fakes
)

# The same with the framework KRunner, as if the user was searching
ecm_add_test(test_krunner.cpp
    LINK_LIBRARIES test_environment daemon_process test_fakes KF6::Runner
)
target_compile_definitions(test_krunner PRIVATE
    KRUNNER_DBUS_RUNNER_TESTING=1
    KRUNNER_TEST_DBUS_EXECUTABLE=""  # DaemonProcess starts it
    KRUNNER_TEST_DESKTOP_FILE="${CMAKE_BINARY_DIR}/src/daemon/pl.jkolo.yubikey.oath.runner.desktop"
    PROJECT_VERSION="${PROJECT_VERSION}"
)

# Checks with the real pcscd and the real KWallet. They need more than ctest can expect, see TEST_IMPLEMENTATION.md.
add_library(fake_reader MODULE
    manual/fake_reader.cpp
    mocks/virtual_oath_device.cpp
    mocks/virtual_yubikey.cpp
)
target_include_directories(fake_reader SYSTEM PRIVATE ${PCSCLITE_INCLUDE_DIRS})
target_link_libraries(fake_reader PRIVATE yubikey_oath_shared)
set_target_properties(fake_reader PROPERTIES CXX_VISIBILITY_PRESET default)
add_executable(check_pcscd helpers/isolation.cpp manual/check_pcscd.cpp)
target_link_libraries(check_pcscd PRIVATE daemon_process PkgConfig::PCSCLITE)
add_executable(check_kwallet helpers/isolation.cpp manual/check_kwallet.cpp)
target_link_libraries(check_kwallet PRIVATE daemon_process Qt6::Network)

# Parts of the KRunner plugin and of the settings module
ecm_add_test(test_action_manager.cpp
    ../src/krunner/actions/action_manager.cpp
    ../src/krunner/logging_categories.cpp
    TEST_NAME test_action_manager
    LINK_LIBRARIES test_environment KF6::Runner Qt6::Test
)
ecm_add_test(test_match_builder.cpp
    ../src/krunner/logging_categories.cpp
    ../src/krunner/matching/match_builder.cpp
    TEST_NAME test_match_builder
    LINK_LIBRARIES test_environment test_mocks yubikey_dbus_client KF6::Runner Qt6::Test
)
ecm_add_test(test_proxy_unit.cpp
    LINK_LIBRARIES test_environment yubikey_dbus_client Qt6::Test
)
ecm_add_test(test_yubikey_proxy.cpp
    ../src/shared/ui/change_password_dialog.cpp
    ../src/shared/ui/change_password_dialog_helper.cpp
    ../src/shared/ui/logging_categories.cpp
    ../src/shared/ui/password_dialog.cpp
    ../src/shared/ui/password_dialog_helper.cpp
    TEST_NAME test_yubikey_proxy
    LINK_LIBRARIES test_environment daemon_process yubikey_dbus_client KF6::WidgetsAddons Qt6::Concurrent Qt6::Widgets
)
ecm_add_test(test_device_card_layout.cpp
    ../src/config/device_card_layout.cpp
    TEST_NAME test_device_card_layout
    LINK_LIBRARIES test_environment Qt6::Test
)
ecm_add_test(test_relative_time_formatter.cpp
    ../src/config/relative_time_formatter.cpp
    TEST_NAME test_relative_time_formatter
    LINK_LIBRARIES test_environment Qt6::Test
)

ecm_add_test(test_translations.cpp
    LINK_LIBRARIES test_environment KF6::KCMUtils KF6::Runner Qt6::Test
)
target_compile_definitions(test_translations PRIVATE
    LOCALE_DIR="${CMAKE_BINARY_DIR}/locale"
    RUNNER="$<TARGET_FILE:krunner_yubikey>"
    SETTINGS="$<TARGET_FILE:kcm_krunner_yubikey>"
)
add_dependencies(test_translations krunner_yubikey kcm_krunner_yubikey)

ecm_add_test(test_kcm.cpp
    LINK_LIBRARIES test_environment KF6::CoreAddons KF6::KCMUtils Qt6::Test Qt6::Widgets
)
target_compile_definitions(test_kcm PRIVATE KCM_FILE="$<TARGET_FILE:kcm_krunner_yubikey>")
add_dependencies(test_kcm kcm_krunner_yubikey)

# A test that hangs must not hold up the others for 25 minutes, which is what ctest allows by default
get_directory_property(tests TESTS)
set_tests_properties(${tests} PROPERTIES TIMEOUT 180)
