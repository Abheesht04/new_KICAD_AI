if(NOT DEFINED COPPER_EXECUTABLE OR NOT DEFINED COPPER_SOURCE_DIR OR
   NOT DEFINED COPPER_WORK_DIR)
  message(FATAL_ERROR "COPPER_EXECUTABLE, COPPER_SOURCE_DIR and COPPER_WORK_DIR are required")
endif()

set(input_board "${COPPER_SOURCE_DIR}/tests/fixtures/sample_resistor_lol/sample_resistor_lol.kicad_pcb")
set(placed_board "${COPPER_WORK_DIR}/placed.kicad_pcb")
set(routed_board "${COPPER_WORK_DIR}/routed_partial_or_complete.kicad_pcb")

file(REMOVE_RECURSE "${COPPER_WORK_DIR}")
file(MAKE_DIRECTORY "${COPPER_WORK_DIR}")

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" user place-grid "${input_board}"
          --out "${placed_board}" --grid-nm 500000
          --component-gap-nm 500000 --edge-clearance-nm 500000
  RESULT_VARIABLE place_result
  OUTPUT_VARIABLE place_stdout
  ERROR_VARIABLE place_stderr)
if(NOT place_result EQUAL 0)
  message(FATAL_ERROR "place-grid failed (${place_result})\n${place_stdout}\n${place_stderr}")
endif()
if(NOT EXISTS "${placed_board}")
  message(FATAL_ERROR "place-grid did not produce a PCB")
endif()
if(NOT place_stdout MATCHES "Placement PASS: 5/5")
  message(FATAL_ERROR "place-grid did not report all fixture footprints placed\n${place_stdout}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" user route "${placed_board}"
          --out "${routed_board}" --grid-nm 250000
          --trace-width-nm 200000 --clearance-nm 200000
          --edge-clearance-nm 200000 --layer F.Cu --allow-partial
  RESULT_VARIABLE route_result
  OUTPUT_VARIABLE route_stdout
  ERROR_VARIABLE route_stderr)
if(NOT route_result EQUAL 0 AND NOT route_result EQUAL 3)
  message(FATAL_ERROR "route failed unexpectedly (${route_result})\n${route_stdout}\n${route_stderr}")
endif()
if(NOT EXISTS "${routed_board}")
  message(FATAL_ERROR "route did not write a complete or partial PCB preview\n${route_stdout}\n${route_stderr}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" user board-inspect "${routed_board}"
  RESULT_VARIABLE inspect_result
  OUTPUT_VARIABLE inspect_stdout
  ERROR_VARIABLE inspect_stderr)
if(NOT inspect_result EQUAL 0 OR NOT inspect_stdout MATCHES "Tracks: [1-9][0-9]*")
  message(FATAL_ERROR "routed preview did not reload with tracks\n${inspect_stdout}\n${inspect_stderr}")
endif()

message(STATUS "Placement + route preview CLI test passed (route exit ${route_result})")
