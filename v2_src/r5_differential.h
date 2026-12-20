#ifndef COPPER_R5_DIFFERENTIAL_H
#define COPPER_R5_DIFFERENTIAL_H

#include "r5_drc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct R5DifferentialRuleScope {
  const R5EffectiveRuleEvidence *evidence;
  bool copper_evaluation_complete;
  bool critical;
} R5DifferentialRuleScope;


typedef struct R5DifferentialOptions {
  G2Nm location_tolerance_nm;
  size_t max_records; /* Zero selects the checked worst-case bound. */

} R5DifferentialOptions;

typedef struct R5DifferentialReport {
  R5DifferentialRecord *records;
  size_t record_count;
  size_t record_capacity;

  size_t agreement_count;
  size_t false_positive_count;
  size_t false_negative_count;
  size_t critical_false_negative_count;
  size_t unverified_count;
  size_t not_applicable_count;
  size_t severity_mismatch_count;
  size_t context_mismatch_count;

  size_t eligible_count;
  size_t excluded_from_score_count;

  /* Integer basis points: 10000 = 100.00%. */
  uint32_t agreement_basis_points;
  bool score_valid;
  bool complete;
} R5DifferentialReport;

R5KicadDrcStatus r5_differential_compare(
    const CopperReport *copper,
    const R5KicadDrcReport *kicad,
    const R5DifferentialRuleScope *rules,
    size_t rule_count,
    const R5DifferentialOptions *options,
    Arena *arena,
    R5DifferentialReport *out);

const char *r5_diff_classification_name(R5DiffClassification classification);

#ifdef __cplusplus
}
#endif
#endif
