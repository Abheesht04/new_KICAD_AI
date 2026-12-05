#ifdef NDEBUG
#undef NDEBUG
#endif
#include "r5_differential.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void setup_scope(R5EffectiveRuleEvidence *evidence,
                        R5DifferentialRuleScope *scope) {
  memset(evidence, 0, sizeof(*evidence));
  evidence->fabricator_rule_id = "min_clearance";
  evidence->copper_rule_kind = "dfm.clearance";
  evidence->kicad_rule_id = "clearance";
  evidence->target = R5_RULE_TARGET_NATIVE_CONSTRAINT;
  evidence->equivalence = R5_RULE_EQUIVALENCE_PROVEN;
  evidence->requested_limit_nm = 150000;
  evidence->effective_limit_nm = 150000;
  evidence->has_effective_limit = true;
  evidence->staged_project_hash_verified = true;
  evidence->drc_execution_verified = true;
  evidence->kicad_cli_version_verified = true;
  evidence->severity_scope_verified = true;
  evidence->ignored_rule_inventory_verified = true;
  evidence->project_has_no_ignored_rules = true;
  evidence->project_has_no_drc_exclusions = true;
  scope->evidence = evidence;
  scope->copper_evaluation_complete = true;
  scope->critical = true;
}

static void setup_kicad_report(R5KicadDrcReport *report,
                               R5KicadDrcFinding *finding,
                               R5KicadDrcItem *items, size_t item_count) {
  memset(report, 0, sizeof(*report));
  report->complete = true;
  report->schema_valid = true;
  report->scope_complete = true;
  report->severity_inventory_known = true;
  report->ignored_check_inventory_known = true;
  report->coordinate_units = R5_DRC_UNITS_MM;
  report->findings = finding;
  report->finding_count = finding ? 1u : 0u;
  if (finding) {
    memset(finding, 0, sizeof(*finding));
    finding->domain = R5_DRC_DOMAIN_VIOLATION;
    finding->severity = R5_DRC_SEVERITY_ERROR;
    finding->type = "clearance";
    finding->items = items;
    finding->item_count = item_count;
  }
}

static void test_uuid_matched_findings_agree(void) {
  ReportFinding copper_finding;
  memset(&copper_finding, 0, sizeof(copper_finding));
  copper_finding.status = REPORT_FAIL;
  copper_finding.severity = REPORT_SEVERITY_ERROR;
  copper_finding.rule_id = "dfm.clearance";
  copper_finding.object_uuid_a = "uuid-a";
  copper_finding.object_uuid_b = "uuid-b";
  CopperReport copper = {.findings = &copper_finding, .count = 1u};

  R5KicadDrcItem items[2] = {
      {.uuid = "uuid-b"}, {.uuid = "uuid-a"}};
  R5KicadDrcFinding finding;
  R5KicadDrcReport kicad;
  setup_kicad_report(&kicad, &finding, items, 2u);

  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);

  Arena arena;
  arena_init(&arena, 8192u);
  R5DifferentialReport result;
  R5DifferentialOptions options = {.location_tolerance_nm = 0, .max_records = 0u};
  R5KicadDrcStatus status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, &options, &arena, &result);
  assert(status == R5_KICAD_DRC_OK);
  assert(result.complete && result.score_valid);
  assert(result.record_count == 1u);
  assert(result.agreement_count == 1u);
  assert(result.agreement_basis_points == 10000u);
  assert(strcmp(result.records[0].match_method, "object_uuid_set") == 0);
  arena_destroy(&arena);
}

static void test_unmatched_kicad_critical_finding_is_critical_fn(void) {
  CopperReport copper;
  memset(&copper, 0, sizeof(copper));
  ReportFinding copper_pass;
  memset(&copper_pass, 0, sizeof(copper_pass));
  copper_pass.status = REPORT_PASS;
  copper_pass.rule_id = "dfm.clearance";
  copper_pass.object_uuid_a = "uuid-a";
  copper.findings = &copper_pass;
  copper.count = 1u;

  R5KicadDrcItem item = {.uuid = "uuid-other"};
  R5KicadDrcFinding finding;
  R5KicadDrcReport kicad;
  setup_kicad_report(&kicad, &finding, &item, 1u);

  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);

  Arena arena;
  arena_init(&arena, 8192u);
  R5DifferentialReport result;
  R5KicadDrcStatus status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, NULL, &arena, &result);
  assert(status == R5_KICAD_DRC_OK);
  assert(result.record_count == 2u);
  assert(result.critical_false_negative_count == 1u);
  assert(result.eligible_count == 2u);
  arena_destroy(&arena);
}


static void test_ambiguous_candidates_are_unverified(void) {
  ReportFinding copper_finding;
  memset(&copper_finding, 0, sizeof(copper_finding));
  copper_finding.status = REPORT_FAIL;
  copper_finding.severity = REPORT_SEVERITY_ERROR;
  copper_finding.rule_id = "dfm.clearance";
  copper_finding.object_uuid_a = "uuid-a";
  CopperReport copper = {.findings = &copper_finding, .count = 1u};

  R5KicadDrcItem item_a = {.uuid = "uuid-a"};
  R5KicadDrcItem item_b = {.uuid = "uuid-a"};
  R5KicadDrcFinding findings[2];
  memset(findings, 0, sizeof(findings));
  for (size_t i = 0; i < 2u; ++i) {
    findings[i].domain = R5_DRC_DOMAIN_VIOLATION;
    findings[i].severity = R5_DRC_SEVERITY_ERROR;
    findings[i].type = "clearance";
  }
  findings[0].items = &item_a;
  findings[0].item_count = 1u;
  findings[1].items = &item_b;
  findings[1].item_count = 1u;

  R5KicadDrcReport kicad;
  memset(&kicad, 0, sizeof(kicad));
  kicad.complete = true;
  kicad.schema_valid = true;
  kicad.scope_complete = true;
  kicad.severity_inventory_known = true;
  kicad.ignored_check_inventory_known = true;
  kicad.findings = findings;
  kicad.finding_count = 2u;

  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);

  Arena arena;
  arena_init(&arena, 8192u);
  R5DifferentialReport result;
  R5KicadDrcStatus status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, NULL, &arena, &result);
  assert(status == R5_KICAD_DRC_PARTIAL);
  assert(result.record_count == 3u);
  assert(result.unverified_count == 3u);
  assert(result.eligible_count == 0u);
  assert(!result.score_valid);
  assert(result.records[0].ambiguous_candidate_count == 2u);
  assert(strcmp(result.records[0].reason,
                "AMBIGUOUS_NON_UNIQUE_COPPER_KICAD_MATCH") == 0);
  arena_destroy(&arena);
}

static void test_unproven_threshold_is_excluded_from_score(void) {
  ReportFinding copper_finding;
  memset(&copper_finding, 0, sizeof(copper_finding));
  copper_finding.status = REPORT_FAIL;
  copper_finding.rule_id = "dfm.clearance";
  copper_finding.object_uuid_a = "uuid-a";
  CopperReport copper = {.findings = &copper_finding, .count = 1u};

  R5KicadDrcItem item = {.uuid = "uuid-a"};
  R5KicadDrcFinding finding;
  R5KicadDrcReport kicad;
  setup_kicad_report(&kicad, &finding, &item, 1u);

  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);
  evidence.effective_limit_nm = 200000;

  Arena arena;
  arena_init(&arena, 8192u);
  R5DifferentialReport result;
  R5KicadDrcStatus status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, NULL, &arena, &result);
  assert(status == R5_KICAD_DRC_PARTIAL);
  assert(result.unverified_count == 1u);
  assert(!result.score_valid);
  assert(result.eligible_count == 0u);
  arena_destroy(&arena);
}

static void test_external_project_scope_completes_native_kicad9_report(void) {
  static const char report_json[] =
      "{\"$schema\":\"https://schemas.kicad.org/drc.v1.json\","
      "\"source\":\"staged.kicad_pcb\",\"date\":\"now\","
      "\"kicad_version\":\"9.0.6\",\"coordinate_units\":\"mm\","
      "\"violations\":[],\"unconnected_items\":[],"
      "\"schematic_parity\":[]}";
  Arena arena;
  arena_init(&arena, 8192u);
  R5KicadDrcReport kicad;
  R5KicadDrcStatus parse_status = r5_kicad_drc_parse(
      &arena, report_json, sizeof(report_json) - 1u, &kicad, NULL);
  assert(parse_status == R5_KICAD_DRC_PARTIAL);
  assert(kicad.complete);
  assert(!kicad.scope_complete);
  assert(!kicad.ignored_check_inventory_known);

  ReportFinding pass;
  memset(&pass, 0, sizeof(pass));
  pass.status = REPORT_PASS;
  pass.rule_id = "dfm.clearance";
  CopperReport copper = {.findings = &pass, .count = 1u};
  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);
  R5DifferentialReport result;
  R5KicadDrcStatus diff_status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, NULL, &arena, &result);
  assert(diff_status == R5_KICAD_DRC_OK);
  assert(result.complete && result.score_valid);
  assert(result.agreement_count == 1u);
  arena_destroy(&arena);
}

static void test_severity_mismatch_is_scored_as_disagreement(void) {
  ReportFinding cf;
  memset(&cf, 0, sizeof(cf));
  cf.status = REPORT_FAIL;
  cf.severity = REPORT_SEVERITY_WARNING;
  cf.rule_id = "dfm.clearance";
  cf.object_uuid_a = "uuid-a";
  CopperReport copper = {.findings = &cf, .count = 1u};
  R5KicadDrcItem item = {.uuid = "uuid-a"};
  R5KicadDrcFinding kf;
  R5KicadDrcReport kicad;
  setup_kicad_report(&kicad, &kf, &item, 1u);
  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);
  Arena arena;
  arena_init(&arena, 8192u);
  R5DifferentialReport result;
  R5KicadDrcStatus status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, NULL, &arena, &result);
  assert(status == R5_KICAD_DRC_OK);
  assert(result.severity_mismatch_count == 1u);
  assert(result.eligible_count == 1u);
  assert(result.agreement_count == 0u);
  assert(strcmp(result.records[0].reason,
                "COPPER_AND_KICAD_MATCH_OBJECT_BUT_SEVERITY_DIFFERS") == 0);
  arena_destroy(&arena);
}

static void test_not_applicable_finding_does_not_create_candidate_ambiguity(void) {
  ReportFinding findings[2];
  memset(findings, 0, sizeof(findings));
  findings[0].status = REPORT_NOT_APPLICABLE;
  findings[0].rule_id = "dfm.clearance";
  findings[0].object_uuid_a = "uuid-a";
  findings[1].status = REPORT_FAIL;
  findings[1].severity = REPORT_SEVERITY_ERROR;
  findings[1].rule_id = "dfm.clearance";
  findings[1].object_uuid_a = "uuid-a";
  CopperReport copper = {.findings = findings, .count = 2u};

  R5KicadDrcItem item = {.uuid = "uuid-a"};
  R5KicadDrcFinding kf;
  R5KicadDrcReport kicad;
  setup_kicad_report(&kicad, &kf, &item, 1u);
  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);
  Arena arena;
  arena_init(&arena, 8192u);
  R5DifferentialReport result;
  R5KicadDrcStatus status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, NULL, &arena, &result);
  assert(status == R5_KICAD_DRC_OK);
  assert(result.record_count == 2u);
  assert(result.agreement_count == 1u);
  assert(result.not_applicable_count == 1u);
  assert(result.unverified_count == 0u);
  arena_destroy(&arena);
}

static void test_net_context_is_not_claimed_when_adapter_omits_kicad_nets(void) {
  ReportFinding cf;
  memset(&cf, 0, sizeof(cf));
  cf.status = REPORT_FAIL;
  cf.severity = REPORT_SEVERITY_ERROR;
  cf.rule_id = "dfm.clearance";
  cf.object_uuid_a = "uuid-a";
  cf.net_a = "GND";
  CopperReport copper = {.findings = &cf, .count = 1u};
  R5KicadDrcItem item = {.uuid = "uuid-a"};
  R5KicadDrcFinding kf;
  R5KicadDrcReport kicad;
  setup_kicad_report(&kicad, &kf, &item, 1u);
  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);
  Arena arena;
  arena_init(&arena, 8192u);
  R5DifferentialReport result;
  R5KicadDrcStatus status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, NULL, &arena, &result);
  assert(status == R5_KICAD_DRC_PARTIAL);
  assert(result.unverified_count == 1u);
  assert(result.agreement_count == 0u);
  assert(strcmp(result.records[0].reason,
                "KICAD_ADAPTER_DOES_NOT_RETAIN_NET_CONTEXT_FOR_COMPARISON") == 0);
  arena_destroy(&arena);
}

static void test_layer_mismatch_is_detected_after_object_pairing(void) {
  ReportFinding cf;
  memset(&cf, 0, sizeof(cf));
  cf.status = REPORT_FAIL;
  cf.severity = REPORT_SEVERITY_ERROR;
  cf.rule_id = "dfm.clearance";
  cf.object_uuid_a = "uuid-a";
  cf.layer = "F.Cu";
  CopperReport copper = {.findings = &cf, .count = 1u};
  R5KicadDrcItem item = {.uuid = "uuid-a"};
  R5KicadDrcFinding kf;
  R5KicadDrcReport kicad;
  setup_kicad_report(&kicad, &kf, &item, 1u);
  kf.layer = "B.Cu";
  R5EffectiveRuleEvidence evidence;
  R5DifferentialRuleScope scope;
  setup_scope(&evidence, &scope);
  Arena arena;
  arena_init(&arena, 8192u);
  R5DifferentialReport result;
  R5KicadDrcStatus status = r5_differential_compare(
      &copper, &kicad, &scope, 1u, NULL, &arena, &result);
  assert(status == R5_KICAD_DRC_OK);
  assert(result.context_mismatch_count == 1u);
  assert(result.eligible_count == 1u);
  assert(result.agreement_count == 0u);
  arena_destroy(&arena);
}

int main(void) {
  test_uuid_matched_findings_agree();
  test_unmatched_kicad_critical_finding_is_critical_fn();
  test_unproven_threshold_is_excluded_from_score();
  test_ambiguous_candidates_are_unverified();
  test_external_project_scope_completes_native_kicad9_report();
  test_severity_mismatch_is_scored_as_disagreement();
  test_layer_mismatch_is_detected_after_object_pairing();
  test_not_applicable_finding_does_not_create_candidate_ambiguity();
  test_net_context_is_not_claimed_when_adapter_omits_kicad_nets();
  puts("Copper R5 differential tests: PASS");
  return 0;
}
