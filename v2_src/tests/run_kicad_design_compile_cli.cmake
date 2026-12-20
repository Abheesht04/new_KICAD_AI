if(NOT DEFINED COPPER_EXECUTABLE OR NOT DEFINED COPPER_SOURCE_DIR OR NOT DEFINED COPPER_WORK_DIR)
  message(FATAL_ERROR "COPPER_EXECUTABLE, COPPER_SOURCE_DIR and COPPER_WORK_DIR are required")
endif()
file(REMOVE_RECURSE "${COPPER_WORK_DIR}")
file(MAKE_DIRECTORY "${COPPER_WORK_DIR}")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" design compile
    --intent "${COPPER_SOURCE_DIR}/tests/fixture_design_intent.json"
    --out "${COPPER_WORK_DIR}"
    --symbols-root "${COPPER_SOURCE_DIR}/tests/fixtures/catalogue_resolution/kicad/symbols"
    --footprints-root "${COPPER_SOURCE_DIR}/tests/fixtures/catalogue_resolution/kicad/footprints"
  RESULT_VARIABLE compile_result
  OUTPUT_VARIABLE compile_stdout
  ERROR_VARIABLE compile_stderr)
if(NOT compile_result EQUAL 0)
  message(FATAL_ERROR "Native C design compile failed (${compile_result})\n${compile_stdout}\n${compile_stderr}")
endif()
foreach(required
    "${COPPER_WORK_DIR}/CopperCompilerFixture/CopperCompilerFixture.kicad_sch"
    "${COPPER_WORK_DIR}/CopperCompilerFixture/CopperCompilerFixture.kicad_pcb"
    "${COPPER_WORK_DIR}/CopperCompilerFixture/CopperCompilerFixture.kicad_pro"
    "${COPPER_WORK_DIR}/CopperCompilerFixture/generation_manifest.json")
  if(NOT EXISTS "${required}")
    message(FATAL_ERROR "Native C design compiler did not produce ${required}")
  endif()
endforeach()
message(STATUS "Native C KiCad generation CLI passed; output is deliberately unrouted")

set(context_prompt "${COPPER_SOURCE_DIR}/tests/fixtures/kicad_compiler/asset_context_prompt.txt")
set(context_out "${COPPER_WORK_DIR}/asset_context.json")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" assets context
    --prompt-file "${context_prompt}"
    --symbols-root "${COPPER_SOURCE_DIR}/tests/fixtures/catalogue_resolution/kicad/symbols"
    --footprints-root "${COPPER_SOURCE_DIR}/tests/fixtures/catalogue_resolution/kicad/footprints"
    --out "${context_out}"
  RESULT_VARIABLE context_result
  OUTPUT_VARIABLE context_stdout
  ERROR_VARIABLE context_stderr)
if(NOT context_result EQUAL 0 OR NOT EXISTS "${context_out}")
  message(FATAL_ERROR "Native C asset-context CLI failed (${context_result})\n${context_stdout}\n${context_stderr}")
endif()
file(READ "${context_out}" context_json)
if(NOT context_json MATCHES "Device:R" OR NOT context_json MATCHES "electrical_type")
  message(FATAL_ERROR "Native C asset-context JSON omitted expected symbol metadata")
endif()

set(generated_board "${COPPER_WORK_DIR}/CopperCompilerFixture/CopperCompilerFixture.kicad_pcb")
set(connectivity_txt "${COPPER_WORK_DIR}/connectivity.txt")
set(connectivity_json "${COPPER_WORK_DIR}/connectivity.json")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" user connectivity "${generated_board}"
    --net-purpose VIN=FUNCTIONAL
    --net-purpose GND=POWER
    --report "${connectivity_txt}"
    --json "${connectivity_json}"
  RESULT_VARIABLE connectivity_result
  OUTPUT_VARIABLE connectivity_stdout
  ERROR_VARIABLE connectivity_stderr)
if(NOT connectivity_result EQUAL 0 OR NOT EXISTS "${connectivity_txt}" OR NOT EXISTS "${connectivity_json}")
  message(FATAL_ERROR "Native C connectivity CLI failed (${connectivity_result})\n${connectivity_stdout}\n${connectivity_stderr}")
endif()
file(READ "${connectivity_json}" connectivity_report)
if(NOT connectivity_report MATCHES "NET_HAS_MULTIPLE_COPPER_ISLANDS" OR NOT connectivity_report MATCHES "\"verdict\":\"FAIL\"")
  message(FATAL_ERROR "Unrouted generated board was not explicitly reported as connectivity FAIL")
endif()

# Explicit KiCad-qualified names must also remain valid CLI inputs.
set(connectivity_qualified_txt "${COPPER_WORK_DIR}/connectivity_qualified.txt")
set(connectivity_qualified_json "${COPPER_WORK_DIR}/connectivity_qualified.json")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" user connectivity "${generated_board}"
    --net-purpose /VIN=FUNCTIONAL
    --net-purpose /GND=POWER
    --report "${connectivity_qualified_txt}"
    --json "${connectivity_qualified_json}"
  RESULT_VARIABLE connectivity_qualified_result
  OUTPUT_VARIABLE connectivity_qualified_stdout
  ERROR_VARIABLE connectivity_qualified_stderr)
if(NOT connectivity_qualified_result EQUAL 0 OR
   NOT EXISTS "${connectivity_qualified_txt}" OR
   NOT EXISTS "${connectivity_qualified_json}")
  message(FATAL_ERROR "Qualified KiCad net-name connectivity CLI failed (${connectivity_qualified_result})\n${connectivity_qualified_stdout}\n${connectivity_qualified_stderr}")
endif()

# The explicit route command must create a distinct native PCB, re-open it,
# and prove that both fixture nets are physically connected in the Board model.
set(routed_board "${COPPER_WORK_DIR}/CopperCompilerFixture_routed.kicad_pcb")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" user route "${generated_board}"
    --out "${routed_board}"
    --grid-nm 250000
    --trace-width-nm 200000
    --clearance-nm 200000
    --edge-clearance-nm 200000
    --layer F.Cu
  RESULT_VARIABLE route_result
  OUTPUT_VARIABLE route_stdout
  ERROR_VARIABLE route_stderr)
if(NOT route_result EQUAL 0 OR NOT EXISTS "${routed_board}")
  message(FATAL_ERROR "Native KiCad route CLI failed (${route_result})\n${route_stdout}\n${route_stderr}")
endif()
file(READ "${routed_board}" routed_board_text)
string(FIND "${routed_board_text}" "(segment" routed_segment_position)
string(FIND "${routed_board_text}" "(uuid \"" routed_uuid_position)
if(routed_segment_position LESS 0 OR routed_uuid_position LESS 0)
  message(FATAL_ERROR "Routed PCB is missing KiCad 9 segment/UUID records")
endif()
set(routed_connectivity_json "${COPPER_WORK_DIR}/routed_connectivity.json")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" user connectivity "${routed_board}"
    --net-purpose VIN=FUNCTIONAL
    --net-purpose GND=POWER
    --json "${routed_connectivity_json}"
  RESULT_VARIABLE routed_connectivity_result
  OUTPUT_VARIABLE routed_connectivity_stdout
  ERROR_VARIABLE routed_connectivity_stderr)
if(NOT routed_connectivity_result EQUAL 0 OR NOT EXISTS "${routed_connectivity_json}")
  message(FATAL_ERROR "Routed-board connectivity check failed (${routed_connectivity_result})\n${routed_connectivity_stdout}\n${routed_connectivity_stderr}")
endif()
file(READ "${routed_connectivity_json}" routed_connectivity_report)
if(NOT routed_connectivity_report MATCHES "\"verdict\":\"PASS\"" OR
   NOT routed_connectivity_report MATCHES "NET_CONNECTED")
  message(FATAL_ERROR "Routed KiCad board did not pass Copper connectivity analysis")
endif()
