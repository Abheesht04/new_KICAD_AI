#ifndef COPPER_PART_COMPANION_VERIFY_H
#define COPPER_PART_COMPANION_VERIFY_H

#include "board.h"
#include "design_intent.h"
#include "intent_resolver.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum PartCompanionVerifyStatus {
  PART_COMPANION_VERIFY_PASS = 0,
  PART_COMPANION_VERIFY_FAIL,
  PART_COMPANION_VERIFY_UNVERIFIED,
  PART_COMPANION_VERIFY_ERR_ARGUMENT,
  PART_COMPANION_VERIFY_ERR_MEMORY
} PartCompanionVerifyStatus;

typedef enum PartCompanionIssueSeverity {
  PART_COMPANION_ISSUE_INFO = 0,
  PART_COMPANION_ISSUE_WARNING,
  PART_COMPANION_ISSUE_FAILURE,
  PART_COMPANION_ISSUE_GAP
} PartCompanionIssueSeverity;

typedef struct PartCompanionVerifyIssue {
  PartCompanionIssueSeverity severity;

  const char *rule_id;
  const char *reason_code;

  const char *owner_reference;
  const char *requirement_id;
  const char *companion_reference;

  const char *anchor_symbol_pin;
  const char *net;

  const char *message;
} PartCompanionVerifyIssue;

typedef struct PartCompanionVerifyResult {
  PartCompanionVerifyStatus status;

  PartCompanionVerifyIssue *issues;
  size_t issue_count;
  size_t issue_capacity;
  size_t dropped_issue_count;

  size_t satisfied_requirement_count;
  size_t missing_requirement_count;
  size_t unverified_requirement_count;
  size_t placement_pending_count;

  size_t pass_count;
  size_t fail_count;
  size_t unverified_count;
  size_t warning_count;

  /*
   * Electrical/connectivity requirements are satisfied
   * only when their documented requirements are verified.
   */
  bool connectivity_passed;

  /*
   * False whenever any max-distance rule still awaits
   * actual PCB placement coordinates.
   */
  bool placement_verified;

  bool complete;
  bool passed;

} PartCompanionVerifyResult;

PartCompanionVerifyStatus
part_companion_verify(Arena *arena, const CopperDesignIntent *intent,
                      const CopperIntentResolution *resolution,
                      PartCompanionVerifyResult *out);

/* Post-placement companion verification. The pre-layout verifier above remains
 * available and reports max_distance_nm checks as placement-pending. This
 * variant resolves the named symbol pins through each selected part's
 * symbol-pin-to-footprint-pad map and measures the absolute PCB pad centres.
 * Missing/ambiguous placement or pin-map data remains UNVERIFIED. */
PartCompanionVerifyStatus
part_companion_verify_placed(Arena *arena, const CopperDesignIntent *intent,
                             const CopperIntentResolution *resolution,
                             const Board *board,
                             PartCompanionVerifyResult *out);

const char *part_companion_verify_status_name(PartCompanionVerifyStatus status);

const char *
part_companion_issue_severity_name(PartCompanionIssueSeverity severity);

#ifdef __cplusplus
}
#endif

#endif
