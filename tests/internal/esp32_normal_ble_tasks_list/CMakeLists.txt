cmake_minimum_required(VERSION 3.20)
project(esp32_normal_ble_tasks_list LANGUAGES CXX)
enable_testing()
get_filename_component(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(BORROW "${REPO}/tests/internal/esp32_normal_ble_tasks")
set(UNITS Api Control Core Identity Model Protocol ProvisioningBle ProvisioningController ProvisioningWifi Runtime Security Transport)
set(sources)
foreach(unit IN LISTS UNITS)
 list(APPEND sources "${REPO}/src/BlinkerV2/implementation/Blinker${unit}.cpp")
endforeach()
add_library(list_core_typed STATIC ${sources})
target_include_directories(list_core_typed PUBLIC "${REPO}/src" "${BORROW}" "${BORROW}/stubs" "${REPO}/tests/internal/esp32_product_provision_switch/stubs" "${REPO}/tests/host/stubs" "${REPO}/tests/host/support")
target_compile_features(list_core_typed PUBLIC cxx_std_17)
# Same build-wide PUBLIC layout on every real portable unit and the Product runner.
target_compile_definitions(list_core_typed PUBLIC
 BLINKER_RESOURCE_PROFILE=1 BLINKER_DEVICE_FRAME_SIZE=256
 BLINKER_ENABLE_TASKS=1 BLINKER_ENABLE_TASK_LIST=1
 BLINKER_TASK_CAPACITY=4 BLINKER_TASK_WINDOW_MS=60000 BLINKER_TASK_WRITES=10
 BLINKER_TASK_MIN_START_MS=30000 BLINKER_TASK_MAX_COMMIT_MS=100
 BLINKER_BLE_MAX_SESSIONS=1 BLINKER_BLE_MAX_TX_FRAMES=1
 BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT=1 BLINKER_ENABLE_ADMIN_BLE_TASKS=1
 BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF=1 BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS=1
 ARDUINO_ARCH_ESP32 BLINKER_PRODUCT_WIFI_BLE=1 BLINKER_ESP32_PROVISIONING_DUAL=1
 BLINKER_INTERNAL_ESP32_PROVISIONED_TASKS=1 BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS=1
 BLINKER_OFFICIAL_CLOUD_SESSION_TLS=1 BLINKER_OFFICIAL_MQTT_TLS=1 BLINKER_ESP32_NIMBLE_MAX_PACKET_SIZE=256)
add_executable(list_product_typed runner.cpp)
target_link_libraries(list_product_typed PRIVATE list_core_typed)
if(MSVC)
 target_compile_options(list_core_typed PRIVATE /W4 /showIncludes)
 target_compile_options(list_product_typed PRIVATE /W4 /showIncludes)
endif()
foreach(case IN ITEMS empty multipage stale-revision cloud-compact cloud-multipage
 snapshot-empty snapshot-compact snapshot-pages snapshot-disconnect snapshot-limit snapshot-error snapshot-metadata
 cloud-during-commit cloud-during-write abandoned-prepare disconnected-prepare bounded-dial
 partial-read partial-create partial-timeout partial-disconnect partial-guest partial-plain partial-limit)
 add_test(NAME list_tx1_${case} COMMAND list_product_typed ${case})
 set_tests_properties(list_tx1_${case} PROPERTIES TIMEOUT 15)
endforeach()
