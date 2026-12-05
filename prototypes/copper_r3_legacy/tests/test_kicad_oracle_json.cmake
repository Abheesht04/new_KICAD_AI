if(NOT DEFINED COPPER_SOURCE_DIR OR NOT DEFINED WORK_DIR)
  message(FATAL_ERROR "COPPER_SOURCE_DIR and WORK_DIR are required")
endif()
include("${COPPER_SOURCE_DIR}/tests/kicad_oracle_report.cmake")
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(erc_pass "${WORK_DIR}/erc_pass.json")
file(WRITE "${erc_pass}" [=[{
  "$schema":"https://schemas.kicad.org/erc.v1.json",
  "source":"fixture.kicad_sch",
  "date":"2026-12-03T00:00:00+00:00",
  "kicad_version":"9.0.6",
  "included_severities":["error","warning","exclusion"],
  "sheets":[{"uuid_path":"/aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","path":"Root","violations":[]}]
}]=])
copper_classify_kicad_report("${erc_pass}" erc ERC)
if(NOT ERC_STATUS STREQUAL "PASS" OR NOT ERC_ERRORS EQUAL 0 OR
   NOT ERC_WARNINGS EQUAL 0)
  message(FATAL_ERROR "Clean ERC report misclassified: ${ERC_STATUS}")
endif()

set(drc_excluded "${WORK_DIR}/drc_excluded.json")
file(WRITE "${drc_excluded}" [=[{
  "$schema":"https://schemas.kicad.org/drc.v1.json",
  "source":"fixture.kicad_pcb",
  "date":"2026-12-03T00:00:00+00:00",
  "kicad_version":"9.0.6",
  "coordinate_units":"mm",
  "included_severities":["error","warning","exclusion"],
  "ignored_checks":[],
  "violations":[{"type":"silk_edge_clearance","description":"excluded warning","severity":"warning","excluded":true,"items":[]}],
  "unconnected_items":[],
  "schematic_parity":[]
}]=])
copper_classify_kicad_report("${drc_excluded}" drc DRC_EXCLUDED)
if(NOT DRC_EXCLUDED_STATUS STREQUAL "PASS" OR
   NOT DRC_EXCLUDED_EXCLUDED EQUAL 1 OR
   NOT DRC_EXCLUDED_COVERAGE_STATUS STREQUAL "PASS")
  message(FATAL_ERROR "Excluded DRC finding misclassified")
endif()

set(drc_unconnected "${WORK_DIR}/drc_unconnected.json")
file(WRITE "${drc_unconnected}" [=[{
  "$schema":"https://schemas.kicad.org/drc.v1.json",
  "source":"fixture.kicad_pcb",
  "date":"2026-12-03T00:00:00+00:00",
  "kicad_version":"9.0.6",
  "coordinate_units":"mm",
  "included_severities":["error","warning","exclusion"],
  "ignored_checks":[],
  "violations":[],
  "unconnected_items":[{"type":"unconnected_items","description":"pad not routed","severity":"error","items":[]}],
  "schematic_parity":[]
}]=])
copper_classify_kicad_report("${drc_unconnected}" drc DRC_UNCONNECTED)
if(NOT DRC_UNCONNECTED_STATUS STREQUAL "FAIL" OR
   NOT DRC_UNCONNECTED_UNCONNECTED EQUAL 1)
  message(FATAL_ERROR "Unconnected DRC report misclassified")
endif()

set(drc_unknown "${WORK_DIR}/drc_unknown.json")
file(WRITE "${drc_unknown}" [=[{
  "$schema":"https://schemas.kicad.org/drc.v1.json",
  "source":"fixture.kicad_pcb",
  "date":"2026-12-03T00:00:00+00:00",
  "kicad_version":"9.0.6",
  "coordinate_units":"mm",
  "included_severities":["error","warning","exclusion"],
  "ignored_checks":[],
  "violations":[{"type":"future_rule","description":"unknown severity","severity":"notice","items":[]}],
  "unconnected_items":[],
  "schematic_parity":[]
}]=])
copper_classify_kicad_report("${drc_unknown}" drc DRC_UNKNOWN)
if(NOT DRC_UNKNOWN_STATUS STREQUAL "UNVERIFIED")
  message(FATAL_ERROR "Unknown DRC severity must fail closed")
endif()

message(STATUS "KiCad 9 ERC/DRC JSON report classification tests passed")

set(drc_malformed_items "${WORK_DIR}/drc_malformed_items.json")
file(WRITE "${drc_malformed_items}" [=[{
  "$schema":"https://schemas.kicad.org/drc.v1.json",
  "source":"fixture.kicad_pcb",
  "date":"2026-12-03T00:00:00+00:00",
  "kicad_version":"9.0.6",
  "coordinate_units":"mm",
  "included_severities":["error","warning","exclusion"],
  "ignored_checks":[],
  "violations":[],
  "unconnected_items":[42],
  "schematic_parity":[]
}]=])
copper_classify_kicad_report("${drc_malformed_items}" drc DRC_MALFORMED)
if(NOT DRC_MALFORMED_STATUS STREQUAL "UNVERIFIED")
  message(FATAL_ERROR "Malformed DRC Violation must remain UNVERIFIED")
endif()

set(drc_unknown_included "${WORK_DIR}/drc_unknown_included.json")
file(WRITE "${drc_unknown_included}" [=[{
  "$schema":"https://schemas.kicad.org/drc.v1.json",
  "source":"fixture.kicad_pcb",
  "date":"2026-12-03T00:00:00+00:00",
  "kicad_version":"9.0.6",
  "coordinate_units":"mm",
  "included_severities":["error","warning","exclusion","future-severity"],
  "ignored_checks":[],
  "violations":[],
  "unconnected_items":[],
  "schematic_parity":[]
}]=])
copper_classify_kicad_report("${drc_unknown_included}" drc DRC_UNKNOWN_INCLUDED)
if(NOT DRC_UNKNOWN_INCLUDED_STATUS STREQUAL "UNVERIFIED")
  message(FATAL_ERROR "Unknown included severity must remain UNVERIFIED")
endif()

# Real KiCad 9.0.6 report shape: the report omits included_severities and
# ignored_checks. The invocation log proves --severity-all; ignored-rule
# inventory must remain explicitly UNVERIFIED rather than fabricated.
set(native_erc "${WORK_DIR}/native_erc.json")
set(native_erc_log "${WORK_DIR}/native_erc.log")
file(WRITE "${native_erc}" [=[{
  "$schema":"https://schemas.kicad.org/erc.v1.json",
  "coordinate_units":"mm",
  "date":"2026-12-03T13:59:59+0530",
  "kicad_version":"9.0.6",
  "sheets":[{"path":"/","uuid_path":"/aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa","violations":[]}],
  "source":"CopperCompilerFixture.kicad_sch"
}]=])
file(WRITE "${native_erc_log}" "command=sch erc --format json --severity-all --exit-code-violations\nexit=0\n")
copper_classify_kicad_report("${native_erc}" erc NATIVE_ERC "${native_erc_log}")
if(NOT NATIVE_ERC_STATUS STREQUAL "PASS" OR
   NOT NATIVE_ERC_SEVERITY_SCOPE_STATUS STREQUAL "PASS" OR
   NOT NATIVE_ERC_IGNORED_RULE_INVENTORY_STATUS STREQUAL "UNVERIFIED" OR
   NOT NATIVE_ERC_COVERAGE_STATUS STREQUAL "PARTIAL")
  message(FATAL_ERROR "Native KiCad ERC coverage must separate severity scope from unavailable ignored-rule inventory")
endif()

set(native_drc "${WORK_DIR}/native_drc.json")
set(native_drc_log "${WORK_DIR}/native_drc.log")
file(WRITE "${native_drc}" [=[{
  "$schema":"https://schemas.kicad.org/drc.v1.json",
  "coordinate_units":"mm",
  "date":"2026-12-03T14:00:01+0530",
  "kicad_version":"9.0.6",
  "schematic_parity":[],
  "source":"CopperCompilerFixture.kicad_pcb",
  "unconnected_items":[{"description":"Missing connection between items","items":[],"severity":"error","type":"unconnected_items"}],
  "violations":[{"description":"Library mismatch","items":[],"severity":"warning","type":"lib_footprint_mismatch"}]
}]=])
file(WRITE "${native_drc_log}" "command=pcb drc --format json --severity-all --exit-code-violations --schematic-parity\nexit=5\n")
copper_classify_kicad_report("${native_drc}" drc NATIVE_DRC "${native_drc_log}")
if(NOT NATIVE_DRC_STATUS STREQUAL "FAIL" OR
   NOT NATIVE_DRC_ERRORS EQUAL 1 OR
   NOT NATIVE_DRC_WARNINGS EQUAL 1 OR
   NOT NATIVE_DRC_UNCONNECTED EQUAL 1 OR
   NOT NATIVE_DRC_SEVERITY_SCOPE_STATUS STREQUAL "PASS" OR
   NOT NATIVE_DRC_COVERAGE_STATUS STREQUAL "PARTIAL")
  message(FATAL_ERROR "Native KiCad DRC classification/coverage split failed")
endif()

set(incomplete_scope_log "${WORK_DIR}/incomplete_scope.log")
file(WRITE "${incomplete_scope_log}" "command=pcb drc --format json --severity-error\nexit=0\n")
copper_classify_kicad_report("${native_drc}" drc INCOMPLETE_SCOPE "${incomplete_scope_log}")
if(NOT INCOMPLETE_SCOPE_SEVERITY_SCOPE_STATUS STREQUAL "FAIL" OR
   NOT INCOMPLETE_SCOPE_COVERAGE_STATUS STREQUAL "UNVERIFIED")
  message(FATAL_ERROR "Restricted CLI severity selection must not claim coverage")
endif()
