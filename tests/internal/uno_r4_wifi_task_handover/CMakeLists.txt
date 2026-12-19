cmake_minimum_required(VERSION 3.20)
project(uno_r4_wifi_task_handover LANGUAGES CXX)
enable_testing()
set(BLINKER_PORTABLE_CORE "" CACHE FILEPATH "Portable DeviceV2 core from tests/host")
if(NOT EXISTS "${BLINKER_PORTABLE_CORE}")
  message(FATAL_ERROR "Build blinker_device_v2_core locally first")
endif()
add_executable(uno_wifi_task_handover main.cpp ../../../src/BlinkerV2/implementation/BlinkerUnoR4.cpp)
target_compile_features(uno_wifi_task_handover PRIVATE cxx_std_17)
target_compile_definitions(uno_wifi_task_handover PRIVATE ARDUINO_ARCH_RENESAS_UNO=1)
target_include_directories(uno_wifi_task_handover PRIVATE
    ../../host/stubs/renesas_preferences ../../host/support ../arduino/UnoR4WifiTaskHandover ../../../src)
target_link_libraries(uno_wifi_task_handover PRIVATE "${BLINKER_PORTABLE_CORE}")
add_test(NAME uno_wifi_task_handover COMMAND uno_wifi_task_handover)

option(BLINKER_UNO_PRODUCT_TESTS "Run the UNO Small product startup tests" OFF)
if(NOT BLINKER_UNO_PRODUCT_TESTS)
  return()
endif()

# The standard host suite defaults to a different Client/transport object
# layout. Refuse an unknown or incompatible core before touching that ABI.
get_filename_component(core_dir "${BLINKER_PORTABLE_CORE}" DIRECTORY)
if(NOT EXISTS "${core_dir}/CMakeCache.txt")
  get_filename_component(core_dir "${core_dir}" DIRECTORY)
endif()
file(STRINGS "${core_dir}/CMakeCache.txt" profile REGEX "^BLINKER_HOST_RESOURCE_PROFILE:STRING=1$")
file(STRINGS "${core_dir}/CMakeCache.txt" overrides REGEX "^BLINKER_HOST_MAX_(TRANSPORTS|PEER_SESSIONS):STRING=.+")
if(NOT profile OR overrides)
  message(FATAL_ERROR "UNO product tests require BLINKER_HOST_RESOURCE_PROFILE=1 without capacity overrides")
endif()
set(product_headers stubs ../../host/stubs/renesas_preferences
    ../../host/stubs/portable_ed25519 ../esp32_product_provision_switch/stubs ../../../src)
foreach(mode IN ITEMS button legacy manual)
  set(t uno_wifi_product_${mode})
  add_executable(${t} button_product.cpp ../../../src/BlinkerV2/implementation/BlinkerUnoR4.cpp)
  target_compile_features(${t} PRIVATE cxx_std_17)
  target_compile_definitions(${t} PRIVATE ARDUINO_ARCH_RENESAS_UNO=1 ARDUINO_UNOWIFIR4=1)
  if(NOT mode STREQUAL "manual")
    target_compile_definitions(${t} PRIVATE BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER=1 BLINKER_UNO_WIFI_SETUP_BUTTON_PIN=7)
  endif()
  if(mode STREQUAL "button")
    target_compile_definitions(${t} PRIVATE BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST=1)
  endif()
  target_include_directories(${t} PRIVATE ${product_headers})
  target_link_libraries(${t} PRIVATE "${BLINKER_PORTABLE_CORE}")
  add_test(NAME ${t} COMMAND ${t})
endforeach()

# Combine the protected button transport and the existing four-slot test
# contract in one host graph. No Arduino release profile is selected here.
function(button_tasks target source)
  add_executable(${target} ${source} ../r4_task_build_contract/providers.cpp
      ../../../src/BlinkerV2/implementation/BlinkerUnoR4.cpp)
  target_compile_features(${target} PRIVATE cxx_std_17)
  target_compile_definitions(${target} PRIVATE ARDUINO_ARCH_RENESAS_UNO=1 ARDUINO_UNOWIFIR4=1
      ARDUINO_UNOR4_WIFI=1 BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER=1 BLINKER_UNO_WIFI_SETUP_BUTTON_PIN=7
      BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST=1)
  target_include_directories(${target} PRIVATE ${product_headers} ../../host/support)
  target_link_libraries(${target} PRIVATE "${BLINKER_PORTABLE_CORE}")
  add_test(NAME ${target} COMMAND ${target})
endfunction()
button_tasks(uno_wifi_button_tasks button_tasks.cpp)

# Test the shipped sketch with its empty key and an isolated copy with the
# deterministic host fixture. Do not put a test key in the Arduino example.
set(sketch UnoR4ButtonTasksQuickStart)
set(example "${CMAKE_CURRENT_SOURCE_DIR}/../arduino/${sketch}")
button_tasks(uno_wifi_button_empty button_sketch.cpp)
target_include_directories(uno_wifi_button_empty PRIVATE "${example}")
target_compile_definitions(uno_wifi_button_empty PRIVATE BLINKER_UNO_TEST_EMPTY_KEY=1)
configure_file("${example}/${sketch}.ino" "sketch/${sketch}.ino" COPYONLY)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/sketch/UserCredentials.h"
    CONTENT "#pragma once\nconstexpr auto& R4_DEVICE_KEY = key;\n")
button_tasks(uno_wifi_button_sketch button_sketch.cpp)
target_include_directories(uno_wifi_button_sketch PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/sketch")
add_test(NAME uno_wifi_button_sketch_rpc_fault COMMAND uno_wifi_button_sketch rpc-fault)
add_test(NAME uno_wifi_button_sketch_clock COMMAND uno_wifi_button_sketch clock)
add_test(NAME uno_wifi_button_sketch_holdover COMMAND uno_wifi_button_sketch holdover)
add_test(NAME uno_wifi_button_sketch_late COMMAND uno_wifi_button_sketch late)
add_test(NAME uno_wifi_button_sketch_reconnect COMMAND uno_wifi_button_sketch reconnect)
add_test(NAME uno_wifi_button_sketch_no_time COMMAND uno_wifi_button_sketch no-time)

function(reject name)
  set(t uno_reject_${name})
  add_library(${t} OBJECT EXCLUDE_FROM_ALL reject_setup.cpp)
  target_compile_features(${t} PRIVATE cxx_std_17)
  target_include_directories(${t} PRIVATE ${product_headers})
  target_compile_definitions(${t} PRIVATE ARDUINO_ARCH_RENESAS_UNO=1 ARDUINO_UNOWIFIR4=1
      BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST=1 ${ARGN})
  add_test(NAME ${t} COMMAND "${CMAKE_COMMAND}"
      "-DBUILD_DIR=${CMAKE_BINARY_DIR}" "-DCONFIG=$<CONFIG>" "-DTARGET=${t}"
      "-DEXPECT=UNO button-first setup requires"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/../r4_task_build_contract/expect_failure.cmake")
endfunction()
reject(no_button BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER=1)
reject(no_transport BLINKER_UNO_WIFI_SETUP_BUTTON_PIN=7)
reject(both BLINKER_UNO_WIFI_SETUP_BUTTON_PIN=7 BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER=1
    BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN=1)
