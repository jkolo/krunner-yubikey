# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-2.0-or-later

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Test)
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

add_library(test_mocks STATIC
    mocks/mock_clipboard_manager.cpp
    mocks/mock_configuration_provider.cpp
    mocks/mock_daemon_configuration.cpp
    mocks/mock_dbus_notification_manager.cpp
    mocks/mock_notification_orchestrator.cpp
    mocks/mock_oath_action_coordinator.cpp
    mocks/mock_oath_database.cpp
    mocks/mock_oath_device.cpp
    mocks/mock_oath_device_manager.cpp
    mocks/mock_secret_storage.cpp
    mocks/mock_text_input_provider.cpp
    mocks/mock_touch_handler.cpp
)
target_link_libraries(test_mocks PUBLIC yubikey_oath_core)

# Base class for tests of the whole daemon
add_library(daemon_test STATIC
    fakes/fake_notifications.h
    helpers/daemon_test.cpp
)
target_link_libraries(daemon_test PUBLIC yubikey_oath_core Qt6::Test)

ecm_add_tests(
    test_action_executor.cpp
    test_action_readiness.cpp
    test_async_result.cpp
    test_brand_detection.cpp
    test_credential_finder.cpp
    test_credential_formatter.cpp
    test_credential_id_encoder.cpp
    test_credential_service.cpp
    test_device_capabilities.cpp
    test_device_lifecycle_service.cpp
    test_flexible_display_strategy.cpp
    test_management_protocol.cpp
    test_modifier_key_checker.cpp
    test_nitrokey_model_detector.cpp
    test_notification_orchestrator.cpp
    test_notification_utils.cpp
    test_oath_database.cpp
    test_oath_device.cpp
    test_oath_device_manager.cpp
    test_oath_protocol.cpp
    test_password_derivation.cpp
    test_password_service.cpp
    test_pcsc_worker_pool.cpp
    test_result.cpp
    test_secret_storage.cpp
    test_secret_storage_wallet.cpp
    test_secure_logging.cpp
    test_secure_memory.cpp
    test_touch_handler.cpp
    test_touch_workflow_coordinator.cpp
    test_virtual_key.cpp
    test_yubikey_icon_resolver.cpp
    LINK_LIBRARIES test_environment test_mocks Qt6::Test
)

ecm_add_test(test_clipboard_manager.cpp
    LINK_LIBRARIES test_environment KF6::GuiAddons Qt6::Test
)

ecm_add_tests(
    test_add_credential.cpp
    test_oath_dbus_service.cpp
    LINK_LIBRARIES test_environment daemon_test
)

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

# These start the installed daemon, which would use the real key, so they skip themselves outside of a sandbox
add_library(test_dbus_session STATIC helpers/test_dbus_session.cpp)
target_link_libraries(test_dbus_session PUBLIC Qt6::DBus Qt6::Test)
ecm_add_tests(
    test_e2e_device_lifecycle.cpp
    test_yubikey_proxy.cpp
    LINK_LIBRARIES test_dbus_session yubikey_dbus_client
)
set_tests_properties(test_e2e_device_lifecycle test_yubikey_proxy PROPERTIES RESOURCE_LOCK pcsc_daemon TIMEOUT 120)
