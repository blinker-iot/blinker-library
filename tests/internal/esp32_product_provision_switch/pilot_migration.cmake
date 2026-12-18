# Separate processes ensure all static task owners and BLE sessions are new.
# Only the synthetic HAL's blob bytes travel on the private stdout/stdin pipe.
execute_process(
  COMMAND "${PROGRAM}" migrate "${SCENARIO}"
  COMMAND "${PROGRAM}" resume "${SCENARIO}"
  RESULTS_VARIABLE stages
  TIMEOUT 15)
if(NOT "${stages}" STREQUAL "0;0")
  message(FATAL_ERROR "S3 pilot migration and cold boot failed: ${stages}")
endif()
