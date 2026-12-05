if(NOT DEFINED NGSPICE_EXECUTABLE OR NOT EXISTS "${NGSPICE_EXECUTABLE}")
  message(FATAL_ERROR "NGSPICE_EXECUTABLE is missing or does not exist")
endif()
if(NOT DEFINED NGSPICE_DECK OR NOT EXISTS "${NGSPICE_DECK}")
  message(FATAL_ERROR "NGSPICE_DECK is missing or does not exist")
endif()
execute_process(
  COMMAND "${NGSPICE_EXECUTABLE}" -b "${NGSPICE_DECK}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout
  ERROR_VARIABLE stderr
  TIMEOUT 30)
set(output "${stdout}\n${stderr}")
if(NOT result EQUAL 0)
  message(FATAL_ERROR "ngspice failed (${result})\n${output}")
endif()
if(NOT output MATCHES "COPPER_NGSPICE_DIFFERENTIAL_PASS")
  message(FATAL_ERROR "ngspice did not emit the divider pass marker\n${output}")
endif()
if(output MATCHES "COPPER_NGSPICE_DIFFERENTIAL_FAIL")
  message(FATAL_ERROR "ngspice divider result exceeded tolerance\n${output}")
endif()
message(STATUS "ngspice divider differential passed: VOUT=3.0 V within 1e-9 V")
