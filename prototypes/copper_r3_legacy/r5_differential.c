#include "r5_differential.h"

#include <string.h>

static bool r5_string_equal(const char *a, const char *b) {
  return a && b && strcmp(a, b) == 0;
}

static bool r5_nonempty(const char *s) { return s && s[0] != '\0'; }

static const R5DifferentialRuleScope *r5_scope_for_copper(
    const R5DifferentialRuleScope *rules, size_t count, const char *rule_id) {
  if (!rules || !r5_nonempty(rule_id))
    return NULL;
  const R5DifferentialRuleScope *found = NULL;
  for (size_t i = 0u; i < count; ++i) {
    const R5EffectiveRuleEvidence *e = rules[i].evidence;
    if (e && r5_string_equal(e->copper_rule_kind, rule_id)) {
      if (found)
        return NULL; /* Ambiguous mappings are never score-eligible. */
      found = &rules[i];
    }
  }
  return found;
}

static const R5DifferentialRuleScope *r5_scope_for_kicad(
    const R5DifferentialRuleScope *rules, size_t count, const char *type) {
  if (!rules || !r5_nonempty(type))
    return NULL;
  const R5DifferentialRuleScope *found = NULL;
  for (size_t i = 0u; i < count; ++i) {
    const R5EffectiveRuleEvidence *e = rules[i].evidence;
    if (e && r5_string_equal(e->kicad_rule_id, type)) {
      if (found)
        return NULL;
      found = &rules[i];
    }
  }
  return found;
}

static bool r5_scope_is_score_eligible(const R5DifferentialRuleScope *scope,
                                       const R5KicadDrcReport *kicad) {
  if (!scope || !scope->evidence || !kicad || !kicad->complete ||
      kicad->ignored_check_count != 0u ||
      kicad->unknown_severity_count != 0u)
    return false;
  const R5EffectiveRuleEvidence *e = scope->evidence;
  const bool external_scope_verified =
      e->kicad_cli_version_verified && e->severity_scope_verified &&
      e->ignored_rule_inventory_verified && e->project_has_no_ignored_rules &&
      e->project_has_no_drc_exclusions;
  if ((!kicad->scope_complete || !kicad->ignored_check_inventory_known) &&
      !external_scope_verified)
    return false;
  if (kicad->ignored_check_inventory_known && kicad->ignored_check_count != 0u)
    return false;
  if (!r5_nonempty(e->copper_rule_kind) || !r5_nonempty(e->kicad_rule_id) ||
      e->equivalence != R5_RULE_EQUIVALENCE_PROVEN ||
      (e->target != R5_RULE_TARGET_NATIVE_CONSTRAINT &&
       e->target != R5_RULE_TARGET_CUSTOM_RULE) ||
      !e->has_effective_limit ||
      e->effective_limit_nm != e->requested_limit_nm ||
      !e->staged_project_hash_verified || !e->drc_execution_verified)
    return false;
  return true;
}

static bool r5_copper_has_uuid(const ReportFinding *copper,
                               const char *uuid) {
  return r5_nonempty(uuid) &&
         (r5_string_equal(copper->object_uuid_a, uuid) ||
          r5_string_equal(copper->object_uuid_b, uuid));
}

static bool r5_uuid_pair_matches(const ReportFinding *copper,
                                 const R5KicadDrcFinding *kicad) {
  if (!r5_nonempty(copper->object_uuid_a) &&
      !r5_nonempty(copper->object_uuid_b))
    return false;
  if (kicad->item_count == 0u || !kicad->items)
    return false;
  if (r5_nonempty(copper->object_uuid_a) &&
      !r5_copper_has_uuid(copper, copper->object_uuid_a))
    return false;
  if (r5_nonempty(copper->object_uuid_b) &&
      !r5_copper_has_uuid(copper, copper->object_uuid_b))
    return false;
  bool found_a = !r5_nonempty(copper->object_uuid_a);
  bool found_b = !r5_nonempty(copper->object_uuid_b);
  for (size_t i = 0u; i < kicad->item_count; ++i) {
    const char *uuid = kicad->items[i].uuid;
    if (r5_string_equal(uuid, copper->object_uuid_a))
      found_a = true;
    if (r5_string_equal(uuid, copper->object_uuid_b))
      found_b = true;
  }
  return found_a && found_b;
}

static uint64_t r5_abs_diff_i64(int64_t a, int64_t b) {
  if (a >= b)
    return (uint64_t)a - (uint64_t)b;
  return (uint64_t)b - (uint64_t)a;
}

static bool r5_location_matches(const ReportFinding *copper,
                                const R5KicadDrcFinding *kicad,
                                G2Nm tolerance) {
  if (!copper->has_location || !kicad->has_position || tolerance < 0)
    return false;
  return r5_abs_diff_i64(copper->location.x, kicad->position.x) <=
             (uint64_t)tolerance &&
         r5_abs_diff_i64(copper->location.y, kicad->position.y) <=
             (uint64_t)tolerance;
}

static const char *r5_match_method(const ReportFinding *copper,
                                   const R5KicadDrcFinding *kicad,
                                   G2Nm tolerance) {
  if (r5_uuid_pair_matches(copper, kicad))
    return "object_uuid_set";
  if (r5_location_matches(copper, kicad, tolerance))
    return "layer_and_location_tolerance";
  return NULL;
}

static bool r5_layer_context_mismatch(const ReportFinding *copper,
                                      const R5KicadDrcFinding *kicad) {
  return copper && kicad && r5_nonempty(copper->layer) &&
         r5_nonempty(kicad->layer) &&
         !r5_string_equal(copper->layer, kicad->layer);
}

/* Returns 1 for equal, -1 for a proven mismatch, and 0 if either side does
 * not provide a comparable severity. */
static int r5_compare_severity(const ReportFinding *copper,
                               const R5KicadDrcFinding *kicad) {
  if (!copper || !kicad || kicad->severity == R5_DRC_SEVERITY_UNKNOWN)
    return 0;
  if (copper->severity == REPORT_SEVERITY_INFO)
    return 0;
  if (copper->severity == REPORT_SEVERITY_ERROR)
    return kicad->severity == R5_DRC_SEVERITY_ERROR ? 1 : -1;
  if (copper->severity == REPORT_SEVERITY_WARNING)
    return kicad->severity == R5_DRC_SEVERITY_WARNING ? 1 : -1;
  return 0;
}

static void r5_append_record(R5DifferentialReport *out,
                             const ReportFinding *copper,
                             const R5KicadDrcFinding *kicad,
                             const R5EffectiveRuleEvidence *evidence,
                             R5DiffClassification classification,
                             const char *method, const char *reason,
                             size_t ambiguous_candidate_count) {
  R5DifferentialRecord *record = &out->records[out->record_count++];
  record->copper_finding = copper;
  record->kicad_finding = kicad;
  record->rule_evidence = evidence;
  record->classification = classification;
  record->match_method = method;
  record->reason = reason;
  record->ambiguous_candidate_count = ambiguous_candidate_count;
  switch (classification) {
  case R5_DIFF_AGREEMENT:
    ++out->agreement_count;
    ++out->eligible_count;
    break;
  case R5_DIFF_FALSE_POSITIVE:
    ++out->false_positive_count;
    ++out->eligible_count;
    break;
  case R5_DIFF_FALSE_NEGATIVE:
    ++out->false_negative_count;
    ++out->eligible_count;
    break;
  case R5_DIFF_CRITICAL_FALSE_NEGATIVE:
    ++out->critical_false_negative_count;
    ++out->eligible_count;
    break;
  case R5_DIFF_UNVERIFIED:
    ++out->unverified_count;
    ++out->excluded_from_score_count;
    break;
  case R5_DIFF_NOT_APPLICABLE:
    ++out->not_applicable_count;
    ++out->excluded_from_score_count;
    break;
  case R5_DIFF_SEVERITY_MISMATCH:
    ++out->severity_mismatch_count;
    ++out->eligible_count;
    break;
  case R5_DIFF_CONTEXT_MISMATCH:
    ++out->context_mismatch_count;
    ++out->eligible_count;
    break;
  }
}

static bool r5_copper_finding_is_comparable(const ReportFinding *finding) {
  return finding &&
         (finding->status == REPORT_PASS || finding->status == REPORT_FAIL);
}

static bool r5_copper_has_net_context(const ReportFinding *finding) {
  return finding &&
         (r5_nonempty(finding->net_a) || r5_nonempty(finding->net_b));
}

static bool r5_is_active_kicad_finding(const R5KicadDrcFinding *finding) {
  return finding && finding->domain == R5_DRC_DOMAIN_VIOLATION &&
         !finding->excluded &&
         (finding->severity == R5_DRC_SEVERITY_ERROR ||
          finding->severity == R5_DRC_SEVERITY_WARNING);
}


R5KicadDrcStatus r5_differential_compare(
    const CopperReport *copper, const R5KicadDrcReport *kicad,
    const R5DifferentialRuleScope *rules, size_t rule_count,
    const R5DifferentialOptions *options, Arena *arena,
    R5DifferentialReport *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (!copper || !kicad || !arena || !out ||
      (copper->count != 0u && !copper->findings) ||
      (kicad->finding_count != 0u && !kicad->findings) ||
      (rule_count != 0u && !rules))
    return R5_KICAD_DRC_ERR_ARGUMENT;


  if (copper->count > SIZE_MAX - kicad->finding_count)
    return R5_KICAD_DRC_ERR_RANGE;
  size_t max_records = copper->count + kicad->finding_count;
  if (options && options->max_records != 0u) {
    if (options->max_records < max_records)
      return R5_KICAD_DRC_ERR_RANGE;
    max_records = options->max_records;
  }
  if (max_records > SIZE_MAX / sizeof(*out->records) ||
      copper->count > SIZE_MAX / sizeof(size_t) ||
      kicad->finding_count > SIZE_MAX / sizeof(size_t) ||
      kicad->finding_count > SIZE_MAX / sizeof(bool))
    return R5_KICAD_DRC_ERR_RANGE;

  out->records = (R5DifferentialRecord *)arena_alloc_array(
      arena, sizeof(*out->records), max_records ? max_records : 1u);
  size_t *copper_candidate_count = (size_t *)arena_alloc_array(
      arena, sizeof(*copper_candidate_count), copper->count ? copper->count : 1u);
  size_t *kicad_candidate_count = (size_t *)arena_alloc_array(
      arena, sizeof(*kicad_candidate_count),
      kicad->finding_count ? kicad->finding_count : 1u);
  size_t *first_candidate = (size_t *)arena_alloc_array(
      arena, sizeof(*first_candidate), copper->count ? copper->count : 1u);
  bool *kicad_used = (bool *)arena_alloc_array(
      arena, sizeof(*kicad_used), kicad->finding_count ?
                                  kicad->finding_count : 1u);
  bool *kicad_ambiguous = (bool *)arena_alloc_array(
      arena, sizeof(*kicad_ambiguous), kicad->finding_count ?
                                      kicad->finding_count : 1u);
  if (!out->records || !copper_candidate_count || !kicad_candidate_count ||
      !first_candidate || !kicad_used || !kicad_ambiguous)
    return R5_KICAD_DRC_ERR_MEMORY;

  memset(copper_candidate_count, 0,
         sizeof(*copper_candidate_count) *
             (copper->count ? copper->count : 1u));
  memset(kicad_candidate_count, 0,
         sizeof(*kicad_candidate_count) *
             (kicad->finding_count ? kicad->finding_count : 1u));
  memset(kicad_used, 0,
         sizeof(*kicad_used) *
             (kicad->finding_count ? kicad->finding_count : 1u));
  memset(kicad_ambiguous, 0,
         sizeof(*kicad_ambiguous) *
             (kicad->finding_count ? kicad->finding_count : 1u));
  for (size_t ci = 0u; ci < copper->count; ++ci)
    first_candidate[ci] = SIZE_MAX;
  out->record_capacity = max_records;

  G2Nm tolerance = options ? options->location_tolerance_nm : 0;
  if (tolerance < 0)
    return R5_KICAD_DRC_ERR_ARGUMENT;

  /* Pass 1: construct candidate degrees for a bipartite one-to-one match.
   * We intentionally do not select the first candidate encountered. */
  for (size_t ci = 0u; ci < copper->count; ++ci) {
    const ReportFinding *cf = &copper->findings[ci];
    if (!r5_copper_finding_is_comparable(cf))
      continue;
    const R5DifferentialRuleScope *scope =
        r5_scope_for_copper(rules, rule_count, cf->rule_id);
    const R5EffectiveRuleEvidence *evidence = scope ? scope->evidence : NULL;
    if (!evidence || !r5_nonempty(evidence->kicad_rule_id))
      continue;

    for (size_t ki = 0u; ki < kicad->finding_count; ++ki) {
      const R5KicadDrcFinding *kf = &kicad->findings[ki];
      if (!r5_is_active_kicad_finding(kf) ||
          !r5_string_equal(kf->type, evidence->kicad_rule_id))
        continue;
      if (!r5_match_method(cf, kf, tolerance))
        continue;

      if (copper_candidate_count[ci] == 0u)
        first_candidate[ci] = ki;
      if (copper_candidate_count[ci] < SIZE_MAX)
        ++copper_candidate_count[ci];
      if (kicad_candidate_count[ki] < SIZE_MAX)
        ++kicad_candidate_count[ki];
    }
  }

  for (size_t ki = 0u; ki < kicad->finding_count; ++ki)
    kicad_ambiguous[ki] = kicad_candidate_count[ki] > 1u;

  /* Pass 2: only mutually unique candidate pairs are matched. */
  for (size_t ci = 0u; ci < copper->count; ++ci) {
    const ReportFinding *cf = &copper->findings[ci];
    const R5DifferentialRuleScope *scope =
        r5_scope_for_copper(rules, rule_count, cf->rule_id);
    const R5EffectiveRuleEvidence *evidence = scope ? scope->evidence : NULL;
    bool eligible = r5_scope_is_score_eligible(scope, kicad);

    const R5KicadDrcFinding *matched = NULL;
    const char *method = NULL;
    size_t ambiguous_count = 0u;

    if (copper_candidate_count[ci] != 0u) {
      size_t candidate = first_candidate[ci];
      if (copper_candidate_count[ci] == 1u &&
          candidate != SIZE_MAX &&
          kicad_candidate_count[candidate] == 1u) {
        matched = &kicad->findings[candidate];
        method = r5_match_method(cf, matched, tolerance);
        kicad_used[candidate] = true;
      } else {
        ambiguous_count = copper_candidate_count[ci];
        if (copper_candidate_count[ci] == 1u && candidate != SIZE_MAX)
          ambiguous_count = kicad_candidate_count[candidate];
        /* Mark every candidate connected to this Copper finding. */
        for (size_t ki = 0u; ki < kicad->finding_count; ++ki) {
          const R5KicadDrcFinding *kf = &kicad->findings[ki];
          if (!r5_is_active_kicad_finding(kf) || !evidence ||
              !r5_string_equal(kf->type, evidence->kicad_rule_id) ||
              !r5_match_method(cf, kf, tolerance))
            continue;
          kicad_ambiguous[ki] = true;
        }
      }
    }

    R5DiffClassification classification;
    const char *reason;
    if (ambiguous_count != 0u) {
      classification = R5_DIFF_UNVERIFIED;
      reason = "AMBIGUOUS_NON_UNIQUE_COPPER_KICAD_MATCH";
      method = "ambiguous_candidate_set";
    } else if (!eligible || !scope->copper_evaluation_complete) {
      classification = R5_DIFF_UNVERIFIED;
      reason = "RULE_MAPPING_OR_COPPER_EVALUATION_NOT_PROVEN";
    } else if (cf->status == REPORT_UNVERIFIED ||
               cf->status == REPORT_INVALID_INPUT) {
      classification = R5_DIFF_UNVERIFIED;
      reason = "COPPER_FINDING_NOT_VERIFIED";
    } else if (cf->status == REPORT_NOT_APPLICABLE) {
      classification = R5_DIFF_NOT_APPLICABLE;
      reason = "COPPER_RULE_NOT_APPLICABLE";
    } else if (cf->status == REPORT_FAIL && matched) {
      int severity_match = r5_compare_severity(cf, matched);
      if (r5_layer_context_mismatch(cf, matched)) {
        classification = R5_DIFF_CONTEXT_MISMATCH;
        reason = "COPPER_AND_KICAD_MATCH_OBJECT_BUT_LAYER_DIFFERS";
      } else if (severity_match < 0) {
        classification = R5_DIFF_SEVERITY_MISMATCH;
        reason = "COPPER_AND_KICAD_MATCH_OBJECT_BUT_SEVERITY_DIFFERS";
      } else if (severity_match == 0) {
        classification = R5_DIFF_UNVERIFIED;
        reason = "MATCHED_FINDING_HAS_UNKNOWN_OR_UNMAPPED_SEVERITY";
      } else if (r5_copper_has_net_context(cf)) {
        classification = R5_DIFF_UNVERIFIED;
        reason = "KICAD_ADAPTER_DOES_NOT_RETAIN_NET_CONTEXT_FOR_COMPARISON";
      } else {
        classification = R5_DIFF_AGREEMENT;
        reason = "COPPER_AND_KICAD_REPORT_SAME_RULE_FINDING";
      }
    } else if (cf->status == REPORT_FAIL &&
               (r5_nonempty(cf->object_uuid_a) ||
                r5_nonempty(cf->object_uuid_b) || cf->has_location)) {
      classification = R5_DIFF_FALSE_POSITIVE;
      reason = "COPPER_VIOLATION_HAS_NO_EQUIVALENT_KICAD_FINDING";
    } else if (cf->status == REPORT_FAIL) {
      classification = R5_DIFF_UNVERIFIED;
      reason = "COPPER_FINDING_HAS_NO_MATCHABLE_OBJECT_IDENTITY";
    } else if (cf->status == REPORT_PASS && matched) {
      classification = scope->critical ? R5_DIFF_CRITICAL_FALSE_NEGATIVE
                                       : R5_DIFF_FALSE_NEGATIVE;
      reason = "KICAD_FINDING_MISSED_BY_COPPER";
    } else {
      classification = R5_DIFF_AGREEMENT;
      reason = "BOTH_ENGINES_REPORT_NO_VIOLATION_FOR_CHECKED_OBJECT";
    }

    r5_append_record(out, cf, matched, evidence, classification, method, reason,
                     ambiguous_count);
  }

  /* Pass 3: every unmatched KiCad finding is accounted for exactly once.
   * Ambiguous candidates remain UNVERIFIED, never become false negatives. */
  for (size_t ki = 0u; ki < kicad->finding_count; ++ki) {
    const R5KicadDrcFinding *kf = &kicad->findings[ki];
    if (kicad_used[ki])
      continue;

    if (kicad_ambiguous[ki]) {
      r5_append_record(out, NULL, kf, NULL, R5_DIFF_UNVERIFIED,
                       "ambiguous_candidate_set",
                       "KICAD_FINDING_PART_OF_NON_UNIQUE_MATCH_SET",
                       kicad_candidate_count[ki]);
      continue;
    }

    if (kf->excluded || kf->domain != R5_DRC_DOMAIN_VIOLATION) {
      r5_append_record(out, NULL, kf, NULL, R5_DIFF_NOT_APPLICABLE,
                       "none", kf->excluded
                                   ? "KICAD_FINDING_EXCLUDED_FROM_ACTIVE_DRC"
                                   : "NON_FABRICATION_DRC_DOMAIN", 0u);
      continue;
    }

    const R5DifferentialRuleScope *scope =
        r5_scope_for_kicad(rules, rule_count, kf->type);
    const R5EffectiveRuleEvidence *evidence = scope ? scope->evidence : NULL;
    if (!r5_scope_is_score_eligible(scope, kicad) ||
        !scope->copper_evaluation_complete ||
        kf->severity == R5_DRC_SEVERITY_UNKNOWN) {
      r5_append_record(out, NULL, kf, evidence, R5_DIFF_UNVERIFIED, "none",
                       "KICAD_FINDING_HAS_NO_PROVEN_COMPARABLE_COPPER_SCOPE",
                       0u);
    } else {
      r5_append_record(out, NULL, kf, evidence,
                       scope->critical ? R5_DIFF_CRITICAL_FALSE_NEGATIVE
                                       : R5_DIFF_FALSE_NEGATIVE,
                       "rule_and_unmatched_kicad_finding",
                       "KICAD_REPORTED_VIOLATION_WITH_NO_COPPER_COUNTERPART",
                       0u);
    }
  }

  out->complete = true;
  if (out->eligible_count != 0u &&
      out->agreement_count <= UINT64_MAX / UINT64_C(10000)) {
    uint64_t scaled =
        (uint64_t)out->agreement_count * UINT64_C(10000);
    out->agreement_basis_points =
        (uint32_t)(scaled / (uint64_t)out->eligible_count);
    out->score_valid = true;
  }

  return (out->unverified_count != 0u || !out->score_valid)
             ? R5_KICAD_DRC_PARTIAL
             : R5_KICAD_DRC_OK;
}

const char *r5_diff_classification_name(R5DiffClassification classification) {
  switch (classification) {
  case R5_DIFF_AGREEMENT: return "AGREEMENT";
  case R5_DIFF_FALSE_POSITIVE: return "FALSE_POSITIVE";
  case R5_DIFF_FALSE_NEGATIVE: return "FALSE_NEGATIVE";
  case R5_DIFF_CRITICAL_FALSE_NEGATIVE: return "CRITICAL_FALSE_NEGATIVE";
  case R5_DIFF_UNVERIFIED: return "UNVERIFIED";
  case R5_DIFF_NOT_APPLICABLE: return "NOT_APPLICABLE";
  case R5_DIFF_SEVERITY_MISMATCH: return "SEVERITY_MISMATCH";
  case R5_DIFF_CONTEXT_MISMATCH: return "CONTEXT_MISMATCH";
  default: return "UNKNOWN";
  }
}
