# Manual KiCad 9.0.6 acceptance/evidence collection.
# This classifies native reports and compares a fresh KiCad S-expression
# netlist against Copper's parsed schematic/PCB pad assignments. It is NOT a
# manufacturing-readiness gate; the fixture is intentionally unrouted.

if(NOT DEFINED KICAD_CLI OR NOT DEFINED COPPER_EXE OR
   NOT DEFINED PROJECT_DIR OR NOT DEFINED EVIDENCE_DIR)
  message(FATAL_ERROR "Set KICAD_CLI, COPPER_EXE, PROJECT_DIR and EVIDENCE_DIR")
endif()
if(NOT EXISTS "${KICAD_CLI}" OR NOT EXISTS "${COPPER_EXE}")
  message(FATAL_ERROR "KICAD_CLI or COPPER_EXE does not exist")
endif()
if(EXISTS "${EVIDENCE_DIR}")
  message(FATAL_ERROR "Choose a new evidence directory to avoid stale reports")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/kicad_oracle_report.cmake")

get_filename_component(name "${PROJECT_DIR}" NAME)
set(sch "${PROJECT_DIR}/${name}.kicad_sch")
set(pcb "${PROJECT_DIR}/${name}.kicad_pcb")
set(pro "${PROJECT_DIR}/${name}.kicad_pro")
set(generation_manifest "${PROJECT_DIR}/generation_manifest.json")
set(copper_intent "${PROJECT_DIR}/.copper/intent.json")
set(copper_project_manifest "${PROJECT_DIR}/.copper/manifest.json")
set(drc_rules_file "${PROJECT_DIR}/${name}.kicad_dru")
if(NOT EXISTS "${sch}" OR NOT EXISTS "${pcb}" OR
   NOT EXISTS "${pro}" OR NOT EXISTS "${generation_manifest}" OR
   NOT EXISTS "${copper_intent}" OR NOT EXISTS "${copper_project_manifest}")
  message(FATAL_ERROR "Schematic/PCB/project or generated Copper manifests are missing from ${PROJECT_DIR}")
endif()
file(MAKE_DIRECTORY "${EVIDENCE_DIR}")

# Validate the generated artifact bytes against Copper's generation manifest
# before invoking KiCad. This makes the external oracle evidence bind to the
# exact generation result, rather than only to whatever files happen to exist.
file(READ "${generation_manifest}" generation_json)
string(JSON generation_schema ERROR_VARIABLE generation_json_error GET "${generation_json}" schema)
string(JSON generation_version ERROR_VARIABLE generation_version_error GET "${generation_json}" schema_version)
string(JSON semantic_design_sha ERROR_VARIABLE semantic_sha_error GET "${generation_json}" design_sha256)
string(JSON raw_intent_sha ERROR_VARIABLE raw_sha_error GET "${generation_json}" intent_sha256)
string(LENGTH "${semantic_design_sha}" semantic_sha_length)
string(LENGTH "${raw_intent_sha}" raw_sha_length)
if(NOT generation_json_error STREQUAL "NOTFOUND" OR
   NOT generation_version_error STREQUAL "NOTFOUND" OR
   NOT semantic_sha_error STREQUAL "NOTFOUND" OR
   NOT raw_sha_error STREQUAL "NOTFOUND" OR
   NOT generation_schema STREQUAL "copper.design-compile-manifest" OR
   NOT generation_version EQUAL 3 OR
   NOT semantic_sha_length EQUAL 64 OR
   NOT raw_sha_length EQUAL 64 OR
   NOT semantic_design_sha MATCHES "^[0-9a-fA-F]+$" OR
   NOT raw_intent_sha MATCHES "^[0-9a-fA-F]+$")
  message(FATAL_ERROR "Generation manifest schema/identity is invalid")
endif()

file(SHA256 "${sch}" sch_hash)
file(SHA256 "${pcb}" pcb_hash)
file(SHA256 "${pro}" project_hash)
file(SHA256 "${generation_manifest}" generation_manifest_hash)
file(SHA256 "${copper_intent}" copper_intent_hash)
file(SHA256 "${copper_project_manifest}" copper_project_manifest_hash)
if(NOT raw_intent_sha STREQUAL copper_intent_hash)
  message(FATAL_ERROR "Generation manifest intent hash does not match .copper/intent.json")
endif()
foreach(pair "schematic;${sch_hash}" "pcb;${pcb_hash}" "project;${project_hash}" ".copper/intent.json;${copper_intent_hash}")
  list(GET pair 0 key)
  list(GET pair 1 actual_hash)
  string(JSON recorded_hash ERROR_VARIABLE recorded_error GET "${generation_json}" file_sha256 "${key}")
  if(NOT recorded_error STREQUAL "NOTFOUND" OR NOT recorded_hash STREQUAL actual_hash)
    message(FATAL_ERROR "Generation manifest hash mismatch for ${key}")
  endif()
endforeach()
set(drc_rules_hash_json "null")
set(drc_rules_status "NO_EXTERNAL_DRC_RULE_FILE")
if(EXISTS "${drc_rules_file}")
  file(SHA256 "${drc_rules_file}" drc_rules_hash)
  set(drc_rules_hash_json "\"${drc_rules_hash}\"")
  set(drc_rules_status "EXTERNAL_DRC_RULE_FILE_PRESENT")
endif()

execute_process(COMMAND "${KICAD_CLI}" version RESULT_VARIABLE version_rc
  OUTPUT_VARIABLE version ERROR_VARIABLE version_err
  OUTPUT_STRIP_TRAILING_WHITESPACE)
file(WRITE "${EVIDENCE_DIR}/version.txt" "${version}\n${version_err}\n")
if(NOT version_rc EQUAL 0 OR NOT version MATCHES "^9\\.0\\.6([^0-9]|$)")
  message(FATAL_ERROR "Expected KiCad 9.0.6; actual: ${version} (${version_rc})")
endif()

function(run_rule tag domain command input)
  execute_process(
    COMMAND "${KICAD_CLI}" "${domain}" "${command}"
      --format json --severity-all --exit-code-violations
      --output "${EVIDENCE_DIR}/${tag}.json" ${ARGN} "${input}"
    RESULT_VARIABLE _rc OUTPUT_VARIABLE _stdout ERROR_VARIABLE _stderr)
  set(_effective_command "${domain} ${command} --format json --severity-all --exit-code-violations")
  foreach(_arg IN LISTS ARGN)
    string(APPEND _effective_command " ${_arg}")
  endforeach()
  file(WRITE "${EVIDENCE_DIR}/${tag}.log"
    "command=${_effective_command}\nexit=${_rc}\n${_stdout}\n${_stderr}\n")
  if(NOT (_rc EQUAL 0 OR _rc EQUAL 5) OR
     NOT EXISTS "${EVIDENCE_DIR}/${tag}.json")
    message(FATAL_ERROR "${tag} could not complete; see evidence log")
  endif()
  set(${tag}_rc "${_rc}" PARENT_SCOPE)
endfunction()

run_rule(erc sch erc "${sch}")
run_rule(drc pcb drc "${pcb}" --schematic-parity)

copper_classify_kicad_report("${EVIDENCE_DIR}/erc.json" erc ERC "${EVIDENCE_DIR}/erc.log")
copper_classify_kicad_report("${EVIDENCE_DIR}/drc.json" drc DRC "${EVIDENCE_DIR}/drc.log")

# KiCad's S-expression netlist is Copper's native interchange format. Do not
# confuse a successful XML export with semantic parity.
set(netlist "${EVIDENCE_DIR}/kicad_export.net")
execute_process(
  COMMAND "${KICAD_CLI}" sch export netlist --format kicadsexpr
          --output "${netlist}" "${sch}"
  RESULT_VARIABLE netlist_rc OUTPUT_VARIABLE netlist_stdout
  ERROR_VARIABLE netlist_stderr)
file(WRITE "${EVIDENCE_DIR}/netlist_export.log"
  "exit=${netlist_rc}\n${netlist_stdout}\n${netlist_stderr}\n")
if(NOT netlist_rc EQUAL 0 OR NOT EXISTS "${netlist}")
  message(FATAL_ERROR "KiCad S-expression netlist export failed")
endif()

set(copper_design "${EVIDENCE_DIR}/copper_design.json")
set(copper_report "${EVIDENCE_DIR}/copper_diagnostics.json")
set(copper_manifest "${EVIDENCE_DIR}/copper_import_manifest.json")
execute_process(
  COMMAND "${COPPER_EXE}" design import "${PROJECT_DIR}"
    --netlist "${netlist}"
    --out "${copper_design}"
    --report "${copper_report}"
    --manifest "${copper_manifest}"
    --strict-parity
  RESULT_VARIABLE parity_rc OUTPUT_VARIABLE parity_stdout
  ERROR_VARIABLE parity_stderr)
file(WRITE "${EVIDENCE_DIR}/copper_parity.log"
  "exit=${parity_rc}\n${parity_stdout}\n${parity_stderr}\n")
if(parity_rc EQUAL 0)
  set(parity_status "PASS")
elseif(parity_rc EQUAL 3)
  set(parity_status "FAIL")
else()
  set(parity_status "UNVERIFIED")
endif()

set(parity_counters "")
if(EXISTS "${copper_design}")
  file(READ "${copper_design}" copper_json)
  string(JSON copper_root_type ERROR_VARIABLE copper_json_error TYPE "${copper_json}")
  if(copper_json_error STREQUAL "NOTFOUND" AND copper_root_type STREQUAL "OBJECT")
    foreach(field matched_components missing_footprints extra_footprints
                  pad_net_mismatches missing_pcb_pads unmapped_netlist_nodes)
      string(JSON field_value ERROR_VARIABLE field_error GET "${copper_json}" parity "${field}")
      if(field_error STREQUAL "NOTFOUND")
        string(APPEND parity_counters "${field}=${field_value}\n")
      else()
        string(APPEND parity_counters "${field}=UNAVAILABLE\n")
        set(parity_status "UNVERIFIED")
      endif()
    endforeach()
  else()
    set(parity_status "UNVERIFIED")
  endif()
else()
  set(parity_status "UNVERIFIED")
endif()

file(SHA256 "${EVIDENCE_DIR}/erc.json" erc_hash)
file(SHA256 "${EVIDENCE_DIR}/drc.json" drc_hash)
file(SHA256 "${EVIDENCE_DIR}/erc.log" erc_log_hash)
file(SHA256 "${EVIDENCE_DIR}/drc.log" drc_log_hash)
file(SHA256 "${EVIDENCE_DIR}/version.txt" kicad_version_hash)
file(SHA256 "${EVIDENCE_DIR}/netlist_export.log" netlist_log_hash)
file(SHA256 "${EVIDENCE_DIR}/copper_parity.log" parity_log_hash)
file(SHA256 "${netlist}" netlist_hash)
set(copper_design_hash "")
set(copper_report_hash "")
set(copper_manifest_hash "")
if(EXISTS "${copper_design}")
  file(SHA256 "${copper_design}" copper_design_hash)
endif()
if(EXISTS "${copper_report}")
  file(SHA256 "${copper_report}" copper_report_hash)
endif()
if(EXISTS "${copper_manifest}")
  file(SHA256 "${copper_manifest}" copper_manifest_hash)
endif()

file(WRITE "${EVIDENCE_DIR}/oracle_summary.json"
  "{\n"
  "  \"schema\": \"copper.kicad-oracle-evidence\",\n"
  "  \"schema_version\": 1,\n"
  "  \"kicad_version\": \"9.0.6\",\n"
  "  \"erc\": {\"status\": \"${ERC_STATUS}\", \"coverage_status\": \"${ERC_COVERAGE_STATUS}\", \"severity_scope_status\": \"${ERC_SEVERITY_SCOPE_STATUS}\", \"ignored_rule_inventory_status\": \"${ERC_IGNORED_RULE_INVENTORY_STATUS}\", \"errors\": ${ERC_ERRORS}, \"warnings\": ${ERC_WARNINGS}, \"excluded\": ${ERC_EXCLUDED}},\n"
  "  \"drc\": {\"status\": \"${DRC_STATUS}\", \"coverage_status\": \"${DRC_COVERAGE_STATUS}\", \"severity_scope_status\": \"${DRC_SEVERITY_SCOPE_STATUS}\", \"ignored_rule_inventory_status\": \"${DRC_IGNORED_RULE_INVENTORY_STATUS}\", \"errors\": ${DRC_ERRORS}, \"warnings\": ${DRC_WARNINGS}, \"excluded\": ${DRC_EXCLUDED}, \"unconnected_items\": ${DRC_UNCONNECTED}, \"schematic_parity_findings\": ${DRC_SCHEMATIC_PARITY}},\n"
  "  \"generation_manifest\": {\"integrity_status\": \"PASS\", \"schema_version\": 3, \"design_sha256\": \"${semantic_design_sha}\", \"intent_sha256\": \"${raw_intent_sha}\"},\n"
  "  \"drc_rule_configuration\": {\"status\": \"${drc_rules_status}\", \"external_rule_file_sha256\": ${drc_rules_hash_json}},\n"
  "  \"copper_semantic_parity\": \"${parity_status}\",\n"
  "  \"netlist_export\": \"PASS\",\n"
  "  \"manufacturing_ready\": false,\n"
  "  \"sha256\": {\"schematic\": \"${sch_hash}\", \"pcb\": \"${pcb_hash}\", \"project\": \"${project_hash}\", \"generation_manifest\": \"${generation_manifest_hash}\", \"copper_intent\": \"${copper_intent_hash}\", \"copper_project_manifest\": \"${copper_project_manifest_hash}\", \"erc_report\": \"${erc_hash}\", \"drc_report\": \"${drc_hash}\", \"erc_command_log\": \"${erc_log_hash}\", \"drc_command_log\": \"${drc_log_hash}\", \"kicad_version_output\": \"${kicad_version_hash}\", \"netlist_export_log\": \"${netlist_log_hash}\", \"copper_parity_log\": \"${parity_log_hash}\", \"kicad_netlist\": \"${netlist_hash}\", \"copper_design\": \"${copper_design_hash}\", \"copper_diagnostics\": \"${copper_report_hash}\", \"copper_manifest\": \"${copper_manifest_hash}\"}\n"
  "}\n")

file(WRITE "${EVIDENCE_DIR}/evidence.txt"
  "KiCad: ${version}\n"
  "ERC: ${ERC_STATUS} (coverage ${ERC_COVERAGE_STATUS}; severity scope ${ERC_SEVERITY_SCOPE_STATUS}; ignored-rule inventory ${ERC_IGNORED_RULE_INVENTORY_STATUS}; errors ${ERC_ERRORS}, warnings ${ERC_WARNINGS}, excluded ${ERC_EXCLUDED})\n"
  "DRC: ${DRC_STATUS} (coverage ${DRC_COVERAGE_STATUS}; severity scope ${DRC_SEVERITY_SCOPE_STATUS}; ignored-rule inventory ${DRC_IGNORED_RULE_INVENTORY_STATUS}; errors ${DRC_ERRORS}, warnings ${DRC_WARNINGS}, excluded ${DRC_EXCLUDED}, unconnected ${DRC_UNCONNECTED}, schematic parity ${DRC_SCHEMATIC_PARITY})\n"
  "Generation manifest: integrity PASS; design ${semantic_design_sha}; intent ${raw_intent_sha}\n"
  "KiCad DRC rule configuration: ${drc_rules_status}\n"
  "KiCad netlist export: PASS (S-expression)\n"
  "Copper schematic-to-PCB pad parity: ${parity_status}\n"
  "Copper parity counters:\n${parity_counters}"
  "Manufacturing readiness: NOT EVALUATED\n"
  "The generated fixture is intentionally unrouted; DRC unconnected findings are evidence, not a readiness waiver.\n")

message(STATUS "KiCad oracle evidence collected")
message(STATUS "ERC=${ERC_STATUS}; DRC=${DRC_STATUS}; Copper semantic parity=${parity_status}")
message(STATUS "No manufacturing-readiness claim is made")
