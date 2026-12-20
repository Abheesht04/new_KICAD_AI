#ifndef COPPER_CIRCUIT_COMMIT_H
#define COPPER_CIRCUIT_COMMIT_H

#include "arena.h"
#include "design_intent.h"
#include "pin_review.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperCircuitCommitStatus {
  COPPER_CIRCUIT_COMMIT_OK = 0,
  COPPER_CIRCUIT_COMMIT_PARTIAL,
  COPPER_CIRCUIT_COMMIT_ERR_ARGUMENT,
  COPPER_CIRCUIT_COMMIT_ERR_MEMORY,
  COPPER_CIRCUIT_COMMIT_ERR_SOURCE_STALE,
  COPPER_CIRCUIT_COMMIT_ERR_CONFLICT
} CopperCircuitCommitStatus;

typedef enum CopperCircuitCommitIssueCode {
  COPPER_CIRCUIT_COMMIT_ISSUE_APPROVAL_INCOMPLETE = 0,
  COPPER_CIRCUIT_COMMIT_ISSUE_APPROVER_MISSING,
  COPPER_CIRCUIT_COMMIT_ISSUE_COMPONENT_MISSING,
  COPPER_CIRCUIT_COMMIT_ISSUE_PIN_ASSIGNED_OTHER_NET,
  COPPER_CIRCUIT_COMMIT_ISSUE_PIN_ALREADY_NO_CONNECT,
  COPPER_CIRCUIT_COMMIT_ISSUE_PIN_CONNECTED_AND_NO_CONNECT,
  COPPER_CIRCUIT_COMMIT_ISSUE_PROPOSAL_INVALID,
  COPPER_CIRCUIT_COMMIT_ISSUE_SOURCE_HASH_MISSING,
  COPPER_CIRCUIT_COMMIT_ISSUE_SOURCE_CHANGED
} CopperCircuitCommitIssueCode;

typedef struct CopperCircuitCommitIssue {
  size_t proposal_index;
  CopperCircuitCommitIssueCode code;
  const char *reference;
  const char *pin;
  const char *net_name;
  const char *message;
} CopperCircuitCommitIssue;

typedef struct CopperCircuitCommitResult {
  CopperCircuitCommitStatus status;
  CopperDesignIntent intent;

  size_t proposals_read;
  size_t proposals_approved;
  size_t proposals_pending;
  size_t proposals_rejected;
  size_t proposals_committed;
  size_t proposals_already_present;
  size_t nets_created;
  size_t connections_created;
  size_t no_connects_created;

  CopperCircuitCommitIssue *issues;
  size_t issue_count;
  bool source_integrity_verified;
  bool committed;
} CopperCircuitCommitResult;

/*
 * Applies only explicitly approved, human-reviewed proposals.
 *
 * Requirements:
 * - bundle->source_files_unchanged must be true;
 * - every approved proposal must carry a non-empty reviewed_by;
 * - evidence carrying a source path must carry a matching SHA-256;
 * - conflicting pin assignments abort the entire commit;
 * - pending/rejected proposals are never applied.
 *
 * The original intent and review bundle are not modified. The returned
 * intent shares unchanged base records and uses arena-owned expanded arrays.
 * The caller must keep the base intent and bundle alive for the result's
 * lifetime. The returned intent can be passed to copper_design_pipeline_run().
 */
CopperCircuitCommitStatus copper_circuit_commit_approved(
    Arena *arena, const CopperDesignIntent *base,
    const CopperPinReviewBundle *bundle, CopperCircuitCommitResult *out);

const char *copper_circuit_commit_status_name(CopperCircuitCommitStatus status);
const char *copper_circuit_commit_issue_name(CopperCircuitCommitIssueCode code);

#ifdef __cplusplus
}
#endif
#endif
