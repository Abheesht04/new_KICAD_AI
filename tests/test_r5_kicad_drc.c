#ifdef NDEBUG
#undef NDEBUG
#endif
#include "r5_kicad_drc.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_complete_report_and_exact_coordinates(void) {
  static const char json[] =
      "{\"$schema\":\"https://schemas.kicad.org/drc.v1.json\","
      "\"source\":\"fixture.kicad_pcb\",\"date\":\"2026-12-04\","
      "\"kicad_version\":\"9.0.6\",\"coordinate_units\":\"mm\","
      "\"included_severities\":[\"error\",\"warning\",\"exclusion\"],"
      "\"ignored_checks\":[],"
      "\"violations\":[{\"type\":\"clearance\","
      "\"description\":\"too close\",\"severity\":\"error\","
      "\"pos\":{\"x\":1.25,\"y\":-2.0},\"layer\":\"F.Cu\","
      "\"items\":[{\"uuid\":\"10000000-0000-4000-8000-000000000001\","
      "\"description\":\"track\",\"pos\":{\"x\":1.25,\"y\":-2.0}}]}],"
      "\"unconnected_items\":[],\"schematic_parity\":[]}";
  Arena arena;
  arena_init(&arena, 4096u);
  R5KicadDrcReport report;
  R5KicadDrcError error;
  R5KicadDrcStatus status = r5_kicad_drc_parse(
      &arena, json, sizeof(json) - 1u, &report, &error);
  assert(status == R5_KICAD_DRC_OK);
  assert(report.complete && report.schema_valid && report.scope_complete);
  assert(report.ignored_check_inventory_known);
  assert(report.finding_count == 1u && report.error_count == 1u);
  assert(report.findings[0].has_position);
  assert(report.findings[0].position.x == 1250000);
  assert(report.findings[0].position.y == -2000000);
  assert(report.findings[0].item_count == 1u);
  assert(strcmp(report.findings[0].items[0].uuid,
                "10000000-0000-4000-8000-000000000001") == 0);
  arena_destroy(&arena);
}

static void test_missing_optional_inventories_are_partial(void) {
  static const char json[] =
      "{\"$schema\":\"https://schemas.kicad.org/drc.v1.json\","
      "\"source\":\"x.kicad_pcb\",\"date\":\"now\","
      "\"kicad_version\":\"9.0.6\",\"coordinate_units\":\"mm\","
      "\"violations\":[],\"unconnected_items\":[],"
      "\"schematic_parity\":[]}";
  Arena arena;
  arena_init(&arena, 4096u);
  R5KicadDrcReport report;
  R5KicadDrcStatus status =
      r5_kicad_drc_parse(&arena, json, sizeof(json) - 1u, &report, NULL);
  assert(status == R5_KICAD_DRC_PARTIAL);
  assert(report.complete);
  assert(!report.severity_inventory_known);
  assert(!report.ignored_check_inventory_known);
  arena_destroy(&arena);
}

static void test_unknown_severity_is_retained_and_partial(void) {
  static const char json[] =
      "{\"$schema\":\"https://schemas.kicad.org/drc.v1.json\","
      "\"source\":\"x\",\"date\":\"now\",\"kicad_version\":\"9\","
      "\"coordinate_units\":\"mm\","
      "\"included_severities\":[\"error\",\"warning\",\"exclusion\"],"
      "\"ignored_checks\":[],"
      "\"violations\":[{\"type\":\"future\",\"description\":\"future\","
      "\"severity\":\"notice\",\"items\":[]}],"
      "\"unconnected_items\":[],\"schematic_parity\":[]}";
  Arena arena;
  arena_init(&arena, 4096u);
  R5KicadDrcReport report;
  R5KicadDrcStatus status =
      r5_kicad_drc_parse(&arena, json, sizeof(json) - 1u, &report, NULL);
  assert(status == R5_KICAD_DRC_PARTIAL);
  assert(report.complete);
  assert(report.finding_count == 1u);
  assert(report.unknown_severity_count == 1u);
  arena_destroy(&arena);
}


static void test_ignored_checks_are_retained_and_not_clean_scope(void) {
  static const char json[] =
      "{\"$schema\":\"https://schemas.kicad.org/drc.v1.json\","
      "\"source\":\"x.kicad_pcb\",\"date\":\"now\","
      "\"kicad_version\":\"9.0.6\",\"coordinate_units\":\"mm\","
      "\"included_severities\":[\"error\",\"warning\",\"exclusion\"],"
      "\"ignored_checks\":[{\"key\":\"clearance\","
      "\"description\":\"Clearance checks ignored\"}],"
      "\"violations\":[],\"unconnected_items\":[],"
      "\"schematic_parity\":[]}";
  Arena arena;
  arena_init(&arena, 4096u);
  R5KicadDrcReport report;
  R5KicadDrcStatus status =
      r5_kicad_drc_parse(&arena, json, sizeof(json) - 1u, &report, NULL);
  assert(status == R5_KICAD_DRC_OK);
  assert(report.schema_valid && report.complete);
  assert(strcmp(report.schema,
                "https://schemas.kicad.org/drc.v1.json") == 0);
  assert(report.scope_complete);
  assert(report.ignored_check_inventory_known);
  assert(report.ignored_check_count == 1u);
  assert(strcmp(report.ignored_checks[0].key, "clearance") == 0);
  arena_destroy(&arena);
}

int main(void) {
  test_complete_report_and_exact_coordinates();
  test_missing_optional_inventories_are_partial();
  test_unknown_severity_is_retained_and_partial();
  test_ignored_checks_are_retained_and_not_clean_scope();
  puts("Copper R5 KiCad DRC parser tests: PASS");
  return 0;
}
