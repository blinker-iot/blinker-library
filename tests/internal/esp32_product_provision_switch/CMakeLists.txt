cmake_minimum_required(VERSION 3.20)
project(esp32_product_provision_switch LANGUAGES CXX)
enable_testing()
get_filename_component(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(UNITS Api Control Core Identity Model Protocol ProvisioningBle ProvisioningController ProvisioningWifi Runtime Security Transport)
foreach(unit IN LISTS UNITS)
  list(APPEND SOURCES "${REPO}/src/BlinkerV2/implementation/Blinker${unit}.cpp")
endforeach()
add_library(switch_portable STATIC ${SOURCES})
target_include_directories(switch_portable PUBLIC "${REPO}/src")
target_compile_definitions(switch_portable PUBLIC BLINKER_RESOURCE_PROFILE=1
 BLINKER_ENABLE_TASKS=1 BLINKER_ENABLE_TASK_LIST=1 BLINKER_TASK_CAPACITY=4
 BLINKER_TASK_WINDOW_MS=60000 BLINKER_TASK_WRITES=10 BLINKER_TASK_MIN_START_MS=30000 BLINKER_TASK_MAX_COMMIT_MS=100)
target_compile_features(switch_portable PUBLIC cxx_std_17)
add_executable(provision_switch runner.cpp)
target_link_libraries(provision_switch PRIVATE switch_portable)
target_include_directories(provision_switch PRIVATE stubs "${REPO}/tests/host/stubs" "${REPO}/tests/host/support")
target_include_directories(provision_switch BEFORE PRIVATE "${REPO}/tests/host/stubs/esp32_wifi")
target_compile_definitions(provision_switch PRIVATE BLINKER_TEST_NATIVE_ESP32_STATION=1)
target_compile_definitions(provision_switch PRIVATE ARDUINO_ARCH_ESP32 BLINKER_PRODUCT_WIFI_BLE=1
 BLINKER_ESP32_PROVISIONING_DUAL=1 BLINKER_INTERNAL_ESP32_PROVISIONED_TASKS=1 BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS=1
 BLINKER_OFFICIAL_CLOUD_SESSION_TLS=1 BLINKER_OFFICIAL_MQTT_TLS=1 BLINKER_ESP32_NIMBLE_MAX_PACKET_SIZE=256)
if(MSVC)
 target_compile_options(provision_switch PRIVATE /W4 /showIncludes)
endif()
foreach(case roundtrip active-to-selected active-same-mode direct-host-retirement active-cleanup-expires end-not-deinit late-deinit repeated-poll failed-deinit expired-late-deinit callback-inflight closing-rejects-callback original-window same-mode-no-renew invalid-reentrant end-cancels-intent stale-window-callback fix_direct_held fix_direct_stop_failure fix_credential_commit_failure)
 add_test(NAME actual_product_${case} COMMAND provision_switch ${case})
endforeach()
foreach(case fix_pending_commit_failure fix_business_wouldblock fix_first_business_error fix_inflight_end_failure fix_inflight_end_wouldblock
 failed-ble-ap failed-ap-ble failed-first switch-before-result retry-connected failed-write-late-success
 ended-before-result overlapping-candidates
 restart-after-fault-ble restart-after-fault-ap
 association-ble-ap association-ap-ble association-timeout
 deadline-exact deadline-after deadline-before deadline-switched deadline-queued deadline-wrap deadline-config deadline-inflight
 replace-pending replace-cold replace-password replace-same replace-confirmed replace-no-prior
 replace-bad-prior replace-rollback-fails replace-profile-fails replace-selector-fails)
 add_test(NAME actual_product_${case} COMMAND provision_switch ${case})
endforeach()

add_library(maintenance_portable STATIC ${SOURCES})
target_include_directories(maintenance_portable PUBLIC "${REPO}/src")
target_compile_features(maintenance_portable PUBLIC cxx_std_17)
target_compile_definitions(maintenance_portable PUBLIC BLINKER_RESOURCE_PROFILE=1 BLINKER_ENABLE_TASKS=1 BLINKER_ENABLE_TASK_LIST=1 BLINKER_TASK_CAPACITY=4 BLINKER_TASK_WINDOW_MS=60000 BLINKER_TASK_WRITES=10 BLINKER_TASK_MIN_START_MS=30000 BLINKER_TASK_MAX_COMMIT_MS=100 BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE=1)
add_executable(network_maintenance network_maintenance.cpp)
target_link_libraries(network_maintenance PRIVATE maintenance_portable)
target_include_directories(network_maintenance PRIVATE stubs "${REPO}/tests/host/stubs" "${REPO}/tests/host/support")
target_compile_definitions(network_maintenance PRIVATE ARDUINO_ARCH_ESP32 BLINKER_PRODUCT_WIFI_BLE=1 BLINKER_ESP32_PROVISIONING_DUAL=1 BLINKER_INTERNAL_ESP32_PROVISIONED_TASKS=1 BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS=1 BLINKER_OFFICIAL_CLOUD_SESSION_TLS=1 BLINKER_OFFICIAL_MQTT_TLS=1 BLINKER_ESP32_NIMBLE_MAX_PACKET_SIZE=256 BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE=1)
foreach(case roundtrip zero-session zero-reused-session reused-session handshake-retired cleanup-retired queued-retired nonce-expired bad-proof-once control-only query-unknown result-settlement close-during-root-read held-retirement ledger-capacity conflicting-id
             reopen-ble-challenge reopen-ap-challenge reopen-ap-request reopen-ap-proof reopen-ap-reply reopen-ap-result reopen-ap-live reopen-ap-busy
             interrupted-switch interrupted-same-target end-after-start abandoned-result retired-result retired-challenge held-collect collect-no-memory)
 add_test(NAME actual_network_maintenance_${case} COMMAND network_maintenance ${case})
endforeach()

add_test(NAME actual_network_maintenance_deadline COMMAND network_maintenance deadline-native)
add_executable(network_maintenance_direct network_maintenance_direct.cpp)
target_link_libraries(network_maintenance_direct PRIVATE maintenance_portable)
target_include_directories(network_maintenance_direct PRIVATE stubs "${REPO}/tests/host/stubs" "${REPO}/tests/host/support")
target_compile_definitions(network_maintenance_direct PRIVATE ARDUINO_ARCH_ESP32 BLINKER_PRODUCT_WIFI_BLE=1 BLINKER_ESP32_PROVISIONING_DUAL=1 BLINKER_INTERNAL_ESP32_PROVISIONED_TASKS=1 BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS=1 BLINKER_OFFICIAL_CLOUD_SESSION_TLS=1 BLINKER_OFFICIAL_MQTT_TLS=1 BLINKER_ESP32_NIMBLE_MAX_PACKET_SIZE=256)
foreach(case feature-withdrawn frame-downgrade permission-withdrawn stop)
 add_test(NAME actual_network_direct_${case} COMMAND network_maintenance_direct ${case})
endforeach()

# Verify the actual Admin + Method2 + DirectSecure graph used by S3DualTasksOta.
add_library(maintenance_s3 STATIC ${SOURCES})
target_compile_features(maintenance_s3 PUBLIC cxx_std_17)
target_include_directories(maintenance_s3 PUBLIC "../esp32_normal_ble_tasks/stubs" stubs "${REPO}/tests/host/stubs" "${REPO}/tests/host/support" "${REPO}/src")
target_compile_definitions(maintenance_s3 PUBLIC $<TARGET_PROPERTY:maintenance_portable,COMPILE_DEFINITIONS>
 BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT=1 BLINKER_ENABLE_ADMIN_BLE_TASKS=1
 BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF=1 BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS=1
 BLINKER_DEVICE_FRAME_SIZE=256 BLINKER_DEVICE_MAX_FIELDS=24 BLINKER_DEVICE_PATCH_SIZE=192
 BLINKER_DEVICE_STATE_ARENA_SIZE=192 BLINKER_MAX_TRANSPORTS=2 BLINKER_MAX_PEER_SESSIONS=2
 BLINKER_RELIABLE_RECEIVE_WINDOW=1 BLINKER_BLE_MAX_SESSIONS=1 BLINKER_BLE_MAX_TX_FRAMES=1 BLINKER_TELEMETRY_LEASE_SLOTS=2)
add_executable(network_maintenance_secure network_maintenance_secure.cpp)
add_executable(network_maintenance_exchange network_maintenance_exchange.cpp)
target_link_libraries(network_maintenance_exchange PRIVATE maintenance_s3)
target_compile_definitions(network_maintenance_exchange PRIVATE $<TARGET_PROPERTY:network_maintenance_direct,COMPILE_DEFINITIONS>)
target_link_libraries(network_maintenance_secure PRIVATE maintenance_s3)
target_compile_definitions(network_maintenance_secure PRIVATE $<TARGET_PROPERTY:network_maintenance_direct,COMPILE_DEFINITIONS>)
add_executable(network_maintenance_without_ble_tasks network_maintenance_secure.cpp)
target_link_libraries(network_maintenance_without_ble_tasks PRIVATE maintenance_portable)
target_include_directories(network_maintenance_without_ble_tasks PRIVATE "../esp32_normal_ble_tasks/stubs" stubs "${REPO}/tests/host/stubs" "${REPO}/tests/host/support")
target_compile_definitions(network_maintenance_without_ble_tasks PRIVATE $<TARGET_PROPERTY:network_maintenance_direct,COMPILE_DEFINITIONS>)
add_test(NAME actual_network_secure_task_damaged COMMAND network_maintenance_secure task-damaged)
add_test(NAME actual_network_secure_task_health COMMAND network_maintenance_secure task-health)
add_test(NAME actual_network_secure_task_empty_recovery COMMAND network_maintenance_secure task-empty-recovery)
add_test(NAME actual_network_secure_task_occupied-collect COMMAND network_maintenance_secure task-occupied-collect)
foreach(case cloud-start cloud-collect cloud-disconnect cloud-limit cloud-partial cloud-idle)
 add_test(NAME actual_network_secure_${case} COMMAND network_maintenance_secure ${case})
endforeach()
add_executable(pilot_migration pilot_migration.cpp)
target_link_libraries(pilot_migration PRIVATE maintenance_s3)
target_compile_definitions(pilot_migration PRIVATE $<TARGET_PROPERTY:network_maintenance_direct,COMPILE_DEFINITIONS>)
add_test(NAME actual_pilot_panel COMMAND pilot_migration panel readings)
add_executable(pilot_display pilot_migration.cpp)
target_link_libraries(pilot_display PRIVATE maintenance_s3)
target_compile_definitions(pilot_display PRIVATE $<TARGET_PROPERTY:network_maintenance_direct,COMPILE_DEFINITIONS>
 BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE=1)
add_test(NAME actual_pilot_display COMMAND pilot_display panel readings)
add_test(NAME actual_pilot_periodic COMMAND pilot_migration panel periodic)
add_test(NAME actual_pilot_display_periodic COMMAND pilot_display panel periodic)
foreach(case ble softap softap-reconnect softap-no-info wifi-only bootstrap-only roundtrip-interrupted
             roundtrip-wifi-unavailable)
 add_test(NAME actual_pilot_migration_${case} COMMAND "${CMAKE_COMMAND}"
          "-DPROGRAM=$<TARGET_FILE:pilot_migration>" "-DSCENARIO=${case}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/pilot_migration.cmake")
 set_tests_properties(actual_pilot_migration_${case} PROPERTIES TIMEOUT 20)
endforeach()
foreach(profile secure without_ble_tasks)
 foreach(case limited replay reconnect blocked expired rotated revoked handoff preserve foreign occupied-collect)
  add_test(NAME actual_network_${profile}_${case} COMMAND network_maintenance_${profile} ${case})
 endforeach()
endforeach()

# Explicit target for the gateway test, never a hardware upload.
add_executable(pilot_cloud EXCLUDE_FROM_ALL pilot_cloud.cpp)
target_link_libraries(pilot_cloud PRIVATE maintenance_s3)
target_compile_definitions(pilot_cloud PRIVATE BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE=1)
