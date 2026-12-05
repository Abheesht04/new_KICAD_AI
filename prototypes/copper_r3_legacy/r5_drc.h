#ifndef COPPER_R5_DRC_H
#define COPPER_R5_DRC_H

#include "project_kicad.h"
#include "report.h"
#include "r5_kicad_drc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Where a fabricator requirement is enforced. A rule may be only partially
 * represented in KiCad; target and equivalence are intentionally separate. */
typedef enum R5RuleTarget {
  R5_RULE_TARGET_NATIVE_CONSTRAINT = 0,
  R5_RULE_TARGET_CUSTOM_RULE,
  R5_RULE_TARGET_COPPER_DFM,
  R5_RULE_TARGET_ARTIFACT_DFM,
  R5_RULE_TARGET_UNSUPPORTED
} R5RuleTarget;

typedef enum R5RuleEquivalence {
  R5_RULE_EQUIVALENCE_PROVEN = 0,
  R5_RULE_EQUIVALENCE_CONDITIONAL,
  R5_RULE_EQUIVALENCE_PARTIAL_SCOPE,
  R5_RULE_EQUIVALENCE_NOT_EQUIVALENT,
  R5_RULE_EQUIVALENCE_UNVERIFIED
} R5RuleEquivalence;

typedef struct R5RuleMapping {
  const char *fabricator_rule_id;
  const char *copper_rule_kind;
  R5RuleTarget target;
  R5RuleEquivalence equivalence;
  ProjectBoardRuleKey native_key;
  const char *custom_constraint;
  const char *scope_note;
} R5RuleMapping;

/* A manifest record proves which configuration was intended and applied. A
 * mapping is score-eligible only when equivalence, threshold, staged project
 * identity and DRC execution evidence all agree. */
typedef struct R5EffectiveRuleEvidence {
  const char *fabricator_rule_id;
  const char *copper_rule_kind;
  const char *kicad_rule_id;
  R5RuleTarget target;
  R5RuleEquivalence equivalence;
  int64_t requested_limit_nm;
  int64_t effective_limit_nm;
  bool has_effective_limit;
  bool staged_project_hash_verified;
  bool drc_execution_verified;

  /* External provenance for KiCad 9 reports whose JSON omits the optional
   * included_severities/ignored_checks inventories. These flags must come
   * from the verified staged-project + CLI execution manifest, not inference. */
  bool kicad_cli_version_verified;
  bool severity_scope_verified;
  bool ignored_rule_inventory_verified;
  bool project_has_no_ignored_rules;
  bool project_has_no_drc_exclusions;
} R5EffectiveRuleEvidence;

typedef enum R5DiffClassification {
  R5_DIFF_AGREEMENT = 0,
  R5_DIFF_FALSE_POSITIVE,
  R5_DIFF_FALSE_NEGATIVE,
  R5_DIFF_CRITICAL_FALSE_NEGATIVE,
  R5_DIFF_UNVERIFIED,
  R5_DIFF_NOT_APPLICABLE,
  R5_DIFF_SEVERITY_MISMATCH,
  R5_DIFF_CONTEXT_MISMATCH
} R5DiffClassification;

typedef struct R5DifferentialRecord {
  const ReportFinding *copper_finding;
  const R5KicadDrcFinding *kicad_finding;
  const R5EffectiveRuleEvidence *rule_evidence;
  R5DiffClassification classification;
  const char *match_method;
  const char *reason;
  /* Number of competing candidates when matching is ambiguous. */
  size_t ambiguous_candidate_count;
} R5DifferentialRecord;

#ifdef __cplusplus
}
#endif
#endif /* COPPER_R5_DRC_H */
