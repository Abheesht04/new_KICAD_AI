if(NOT DEFINED COPPER_EXECUTABLE OR NOT DEFINED WORK_ROOT OR
   NOT DEFINED COPPER_SOURCE_DIR)
  message(FATAL_ERROR "COPPER_EXECUTABLE, WORK_ROOT and COPPER_SOURCE_DIR are required")
endif()

file(REMOVE_RECURSE "${WORK_ROOT}")
file(MAKE_DIRECTORY "${WORK_ROOT}")

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" new voltage_divider.kicad_sch
  WORKING_DIRECTORY "${WORK_ROOT}"
  RESULT_VARIABLE new_result
  OUTPUT_VARIABLE new_output
  ERROR_VARIABLE new_error)
if(NOT new_result EQUAL 0)
  message(FATAL_ERROR "copper new failed (${new_result}): ${new_error}\n${new_output}")
endif()

set(project_dir "${WORK_ROOT}/voltage_divider")
set(copper_dir "${project_dir}/.copper")
file(MAKE_DIRECTORY
  "${copper_dir}/intents"
  "${copper_dir}/catalogues"
  "${copper_dir}/kicad/symbols"
  "${copper_dir}/kicad/footprints")
file(COPY "${COPPER_SOURCE_DIR}/examples/english_voltage_divider.r3.json"
  DESTINATION "${copper_dir}/intents")
file(RENAME
  "${copper_dir}/intents/english_voltage_divider.r3.json"
  "${copper_dir}/intents/voltage_divider.r3.json")
file(COPY "${COPPER_SOURCE_DIR}/tests/fixtures/design_pipeline/parts.sx"
  DESTINATION "${copper_dir}/catalogues")
file(COPY "${COPPER_SOURCE_DIR}/tests/fixtures/catalogue_resolution/kicad/symbols/"
  DESTINATION "${copper_dir}/kicad/symbols")
file(COPY "${COPPER_SOURCE_DIR}/tests/fixtures/catalogue_resolution/kicad/footprints/"
  DESTINATION "${copper_dir}/kicad/footprints")

set(build_config [=[
{
  "schema": "copper.build-config",
  "schema_version": 1,
  "r3_intent": ".copper/intents/voltage_divider.r3.json",
  "board": {"width_nm": 180000000, "height_nm": 100000000, "maximum_components": 64},
  "catalogues": [{"path": ".copper/catalogues/parts.sx", "source": "user", "name": "project", "priority": 200}],
  "assets": {"symbol_root": ".copper/kicad/symbols", "footprint_root": ".copper/kicad/footprints"},
  "models": [{"model_id": "dc_source_ideal", "element": "voltage_source", "pins": ["1", "2"], "use_intent_value": true}],
  "require_verified_identity": false
}
]=])
file(WRITE "${copper_dir}/build.json" "${build_config}")

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" build
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE build_result
  OUTPUT_VARIABLE build_output
  ERROR_VARIABLE build_error)
if(NOT build_result EQUAL 0)
  message(FATAL_ERROR "copper build failed (${build_result}): ${build_error}\n${build_output}")
endif()
if(NOT build_output MATCHES "MNA: CONVERGED")
  message(FATAL_ERROR "Build did not report a converged MNA result:\n${build_output}")
endif()
if(NOT build_output MATCHES "R4 adapter: PARTIAL")
  message(FATAL_ERROR "Expected an explicitly qualified PARTIAL native candidate:\n${build_output}")
endif()
if(NOT build_output MATCHES "Candidate remains uncommitted")
  message(FATAL_ERROR "Build did not state the candidate commit boundary:\n${build_output}")
endif()

set(candidate_dir "${copper_dir}/derived/r4_candidates/R000001/unloaded-divider-5v-to-3v")
foreach(required_file
    "${candidate_dir}/unloaded-divider-5v-to-3v.kicad_sch"
    "${candidate_dir}/unloaded-divider-5v-to-3v.kicad_pcb"
    "${candidate_dir}/unloaded-divider-5v-to-3v.kicad_pro"
    "${candidate_dir}/.copper/r3_adapter_report.json"
    "${copper_dir}/reports/build_candidate_R000001.txt")
  if(NOT EXISTS "${required_file}")
    message(FATAL_ERROR "Build did not produce expected artifact: ${required_file}")
  endif()
endforeach()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" status
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE status_result
  OUTPUT_VARIABLE status_output
  ERROR_VARIABLE status_error)
if(NOT status_result EQUAL 0 OR NOT status_output MATCHES "Manufacturing readiness=NO")
  message(FATAL_ERROR "copper status was not honest about readiness: ${status_error}\n${status_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" debug pipeline
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE debug_pipeline_result
  OUTPUT_VARIABLE debug_pipeline_output
  ERROR_VARIABLE debug_pipeline_error)
if(NOT debug_pipeline_result EQUAL 0 OR
   NOT debug_pipeline_output MATCHES "netlist_parity.*unverified" OR
   NOT debug_pipeline_output MATCHES "dfm_routing.*skipped")
  message(FATAL_ERROR "copper debug pipeline omitted stage qualification: ${debug_pipeline_error}\n${debug_pipeline_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" debug --project "${project_dir}"
  WORKING_DIRECTORY "${WORK_ROOT}"
  RESULT_VARIABLE debug_option_result
  OUTPUT_VARIABLE debug_option_output
  ERROR_VARIABLE debug_option_error)
if(NOT debug_option_result EQUAL 0 OR NOT debug_option_output MATCHES "Copper debug")
  message(FATAL_ERROR "copper debug --project did not parse options correctly: ${debug_option_error}\n${debug_option_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" debug mna
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE debug_mna_result
  OUTPUT_VARIABLE debug_mna_output
  ERROR_VARIABLE debug_mna_error)
if(NOT debug_mna_result EQUAL 0 OR
   NOT debug_mna_output MATCHES "intent.mna.net.001.voltage" OR
   NOT debug_mna_output MATCHES "3.000000")
  message(FATAL_ERROR "copper debug mna omitted persisted solver evidence: ${debug_mna_error}\n${debug_mna_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" debug parts
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE debug_parts_result
  OUTPUT_VARIABLE debug_parts_output
  ERROR_VARIABLE debug_parts_error)
if(NOT debug_parts_result EQUAL 0 OR
   NOT debug_parts_output MATCHES "RESOLVED PARTS" OR
   NOT debug_parts_output MATCHES "R1.*pipeline_resistor_1k" OR
   NOT debug_parts_output MATCHES "Device:R")
  message(FATAL_ERROR "copper debug parts omitted resolved catalogue/asset data: ${debug_parts_error}\n${debug_parts_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" debug circuit
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE debug_circuit_result
  OUTPUT_VARIABLE debug_circuit_output
  ERROR_VARIABLE debug_circuit_error)
if(NOT debug_circuit_result EQUAL 0 OR
   NOT debug_circuit_output MATCHES "CIRCUIT: built=true" OR
   NOT debug_circuit_output MATCHES "ELEMENT R1")
  message(FATAL_ERROR "copper debug circuit omitted circuit model details: ${debug_circuit_error}\n${debug_circuit_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" explain intent.mna.scaled_residual
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE explain_result
  OUTPUT_VARIABLE explain_output
  ERROR_VARIABLE explain_error)
if(NOT explain_result EQUAL 0 OR NOT explain_output MATCHES "Scaled residual")
  message(FATAL_ERROR "copper explain failed: ${explain_error}\n${explain_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" report
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE report_result
  OUTPUT_VARIABLE report_output
  ERROR_VARIABLE report_error)
if(NOT report_result EQUAL 0 OR
   NOT EXISTS "${copper_dir}/reports/design_state_candidate.txt")
  message(FATAL_ERROR "copper report failed: ${report_error}\n${report_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" check "${candidate_dir}/unloaded-divider-5v-to-3v.kicad_pcb"
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE check_result
  OUTPUT_VARIABLE check_output
  ERROR_VARIABLE check_error)
if(NOT check_result EQUAL 3 OR
   NOT check_output MATCHES "PASS: board structural validation" OR
   NOT check_output MATCHES "FAIL: 3" OR
   NOT check_output MATCHES "does not run KiCad ERC/DRC")
  message(FATAL_ERROR "copper check did not distinguish structural PASS from unrouted-net FAIL (exit=${check_result}): ${check_error}\n${check_output}")
endif()

# Malformed structured input must not create a candidate snapshot.
set(invalid_parent "${WORK_ROOT}/invalid_input")
file(MAKE_DIRECTORY "${invalid_parent}")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" new invalid_intent.kicad_sch
  WORKING_DIRECTORY "${invalid_parent}"
  RESULT_VARIABLE invalid_new_result
  OUTPUT_VARIABLE invalid_new_output
  ERROR_VARIABLE invalid_new_error)
if(NOT invalid_new_result EQUAL 0)
  message(FATAL_ERROR "Could not create invalid-input fixture project: ${invalid_new_error}\n${invalid_new_output}")
endif()
set(invalid_project "${invalid_parent}/invalid_intent")
file(COPY "${copper_dir}/catalogues" DESTINATION "${invalid_project}/.copper")
file(COPY "${copper_dir}/kicad" DESTINATION "${invalid_project}/.copper")
file(READ "${copper_dir}/build.json" valid_build_config)
file(WRITE "${invalid_project}/.copper/build.json" "${valid_build_config}")
file(MAKE_DIRECTORY "${invalid_project}/.copper/intents")
file(WRITE "${invalid_project}/.copper/intents/voltage_divider.r3.json" "{ invalid json")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" build
  WORKING_DIRECTORY "${invalid_project}"
  RESULT_VARIABLE invalid_build_result
  OUTPUT_VARIABLE invalid_build_output
  ERROR_VARIABLE invalid_build_error)
if(invalid_build_result EQUAL 0 OR
   NOT "${invalid_build_error}${invalid_build_output}" MATCHES "R3 parse failed")
  message(FATAL_ERROR "Malformed R3 JSON was not rejected before candidate creation: ${invalid_build_error}\n${invalid_build_output}")
endif()
if(EXISTS "${invalid_project}/.copper/derived/r4_candidates")
  message(FATAL_ERROR "Malformed R3 JSON created an R4 candidate output directory")
endif()

message(STATUS "Copper CLI build/debug/check end-to-end workflow passed")
