#ifndef COPPER_CIRCUIT_INTENT_REVIEW_H
#define COPPER_CIRCUIT_INTENT_REVIEW_H

#include "arena.h"
#include "design_intent.h"
#include "pin_review.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperIntentReviewStageStatus {
  COPPER_INTENT_REVIEW_STAGE_OK = 0,
  COPPER_INTENT_REVIEW_STAGE_ERR_ARGUMENT,
  COPPER_INTENT_REVIEW_STAGE_ERR_MEMORY,
  COPPER_INTENT_REVIEW_STAGE_ERR_CONFLICT,
  COPPER_INTENT_REVIEW_STAGE_ERR_SOURCE_EVIDENCE
} CopperIntentReviewStageStatus;

typedef struct CopperIntentReviewSource {
  CopperPinEvidenceKind evidence_kind;
  const char *source_path;
  const char *source_sha256;
  const char *source_field;
  bool source_files_unchanged;
} CopperIntentReviewSource;

typedef struct CopperIntentReviewStageReport {
  size_t connections_read;
  size_t no_connects_read;
  size_t proposals_created;
  size_t duplicate_connections_collapsed;
  size_t duplicate_no_connects_collapsed;
} CopperIntentReviewStageReport;

/*
 * Convert an already parsed/validated candidate intent into a human-review
 * transaction:
 *
 * - candidate components, nets, requirements and DFM data are preserved;
 * - candidate connections/no-connects are withheld from base_out;
 * - each unique connectivity claim becomes a PENDING CopperNetProposal;
 * - conflicting assignments fail without publishing a partial result.
 *
 * `source` should identify the R3 proposal JSON or other source from which
 * the candidate intent was derived. When source_path is supplied, a SHA-256
 * is mandatory; the commit stage rechecks it before applying approvals.
 *
 * Output strings/arrays are owned by `arena`. The candidate remains intact.
 */
CopperIntentReviewStageStatus copper_design_intent_stage_review(
    Arena *arena,
    const CopperDesignIntent *candidate,
    const CopperIntentReviewSource *source,
    CopperDesignIntent *base_out,
    CopperPinReviewBundle *bundle_out,
    CopperIntentReviewStageReport *report_out);

const char *copper_intent_review_stage_status_name(
    CopperIntentReviewStageStatus status);

#ifdef __cplusplus
}
#endif
#endif
