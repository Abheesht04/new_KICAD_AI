if(NOT DEFINED COPPER_EXECUTABLE OR NOT EXISTS "${COPPER_EXECUTABLE}")
  message(FATAL_ERROR "COPPER_EXECUTABLE must point to a built copper executable")
endif()
if(NOT DEFINED COPPER_SOURCE_DIR OR NOT IS_DIRECTORY "${COPPER_SOURCE_DIR}")
  message(FATAL_ERROR "COPPER_SOURCE_DIR must point to the source tree")
endif()
if(NOT DEFINED WORK_DIR)
  message(FATAL_ERROR "WORK_DIR is required")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${COPPER_SOURCE_DIR}/tests/fixtures/sample_resistor_lol"
     DESTINATION "${WORK_DIR}")
set(project "${WORK_DIR}/sample_resistor_lol")
set(netlist "${COPPER_SOURCE_DIR}/tests/fixtures/topology_sample.kicad_net")

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" design import "${project}"
    --netlist "${netlist}"
    --out "${WORK_DIR}/non_strict_design.json"
    --report "${WORK_DIR}/non_strict_report.json"
    --manifest "${WORK_DIR}/non_strict_manifest.json"
  RESULT_VARIABLE non_strict_rc
  OUTPUT_VARIABLE non_strict_out
  ERROR_VARIABLE non_strict_err)
if(NOT non_strict_rc EQUAL 0)
  message(FATAL_ERROR
    "Non-strict import should preserve diagnostics and return 0.\n"
    "exit=${non_strict_rc}\n${non_strict_out}\n${non_strict_err}")
endif()
if(NOT non_strict_out MATCHES "Parity: FAIL")
  message(FATAL_ERROR "Non-strict import did not report the parity failure")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" design import "${project}"
    --netlist "${netlist}"
    --out "${WORK_DIR}/strict_design.json"
    --report "${WORK_DIR}/strict_report.json"
    --manifest "${WORK_DIR}/strict_manifest.json"
    --strict-parity
  RESULT_VARIABLE strict_rc
  OUTPUT_VARIABLE strict_out
  ERROR_VARIABLE strict_err)
if(NOT "${strict_rc}" STREQUAL "3")
  message(FATAL_ERROR
    "Strict import must return exit code 3 for FAIL/UNVERIFIED parity.\n"
    "exit=${strict_rc}\n${strict_out}\n${strict_err}")
endif()
if(NOT strict_out MATCHES "Parity: FAIL")
  message(FATAL_ERROR "Strict import did not print its parity failure")
endif()

foreach(path
    "${WORK_DIR}/non_strict_design.json"
    "${WORK_DIR}/non_strict_report.json"
    "${WORK_DIR}/non_strict_manifest.json"
    "${WORK_DIR}/strict_design.json"
    "${WORK_DIR}/strict_report.json"
    "${WORK_DIR}/strict_manifest.json")
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Import output missing: ${path}")
  endif()
endforeach()
message(STATUS "Strict parity CLI exit-code test passed")
