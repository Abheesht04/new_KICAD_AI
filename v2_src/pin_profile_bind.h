
#ifndef COPPER_PIN_PROFILE_BIND_H
#define COPPER_PIN_PROFILE_BIND_H

#include "kicad_asset_resolver.h"
#include "pin_review.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperPinProfileBindStatus {
  COPPER_PIN_PROFILE_BIND_OK = 0,
  COPPER_PIN_PROFILE_BIND_PARTIAL,
  COPPER_PIN_PROFILE_BIND_UNBOUND,
  COPPER_PIN_PROFILE_BIND_NO_MATCH,
  COPPER_PIN_PROFILE_BIND_AMBIGUOUS,
  COPPER_PIN_PROFILE_BIND_ERR_ARGUMENT,
  COPPER_PIN_PROFILE_BIND_ERR_MEMORY
} CopperPinProfileBindStatus;

typedef enum CopperPinProfileBindIssueCode {
  COPPER_PIN_PROFILE_ISSUE_SOURCE_STALE = 0,
  COPPER_PIN_PROFILE_ISSUE_IDENTITY_MISMATCH,
  COPPER_PIN_PROFILE_ISSUE_PACKAGE_MISMATCH,
  COPPER_PIN_PROFILE_ISSUE_PACKAGE_UNKNOWN,
  COPPER_PIN_PROFILE_ISSUE_VARIANT_UNVERIFIED,
  COPPER_PIN_PROFILE_ISSUE_SYMBOL_PIN_MISSING,
  COPPER_PIN_PROFILE_ISSUE_SYMBOL_PIN_AMBIGUOUS,
  COPPER_PIN_PROFILE_ISSUE_PAD_MISSING,
  COPPER_PIN_PROFILE_ISSUE_TERMINAL_NAME_MISSING,
  COPPER_PIN_PROFILE_ISSUE_DUPLICATE_MAPPING,
  COPPER_PIN_PROFILE_ISSUE_MAPPING_CONFLICT,
  COPPER_PIN_PROFILE_ISSUE_PIN_COVERAGE_INCOMPLETE,
  COPPER_PIN_PROFILE_ISSUE_ASSET_VALIDATION_FAILED,
  COPPER_PIN_PROFILE_ISSUE_STRUCTURAL_MATCH_NEEDS_UNIQUENESS,
  COPPER_PIN_PROFILE_ISSUE_PROPOSAL_NOT_APPROVED,
  COPPER_PIN_PROFILE_ISSUE_REVIEWER_MISSING
} CopperPinProfileBindIssueCode;

typedef struct CopperPinProfileBindIssue {
  size_t proposal_index;
  size_t source_row;
  CopperPinProfileBindIssueCode code;
  const char *message;
} CopperPinProfileBindIssue;

typedef struct CopperPinProfileBindOptions {
  /*
   * Set true only after the caller has searched all relevant
   * catalogue candidates and established that this is the
   * sole structural match.
   *
   * Package + pin-number similarity alone is not identity.
   */
  bool structural_candidate_is_unique;

  /*
   * Optional reference for a component-instance profile.
   * Part-definition profiles do not require a reference.
   */
  const char *target_reference;
} CopperPinProfileBindOptions;

typedef struct CopperPinProfileBindResult {
  CopperPinProfileBindStatus status;

  /*
   * Shallow copy of the selected PartRecord, with request-scoped
   * resolved symbol/footprint IDs and generated pin mappings.
   *
   * Original catalogue record is never mutated.
   */
  PartRecord enriched_part;

  PartPinMap *resolved_maps;
  size_t resolved_map_count;

  size_t proposals_considered;
  size_t proposals_bound;
  size_t proposals_ignored;
  size_t proposals_pending;
  size_t proposals_rejected;
  size_t effective_symbol_pin_identities;
  size_t mapped_symbol_pin_identities;

  bool identity_matched;
  bool structural_match;
  bool package_matched;
  bool package_variant_verified;

  bool symbol_asset_available;
  bool footprint_asset_available;
  bool mapping_complete;
  bool mapping_valid_against_assets;
  bool all_mapping_proposals_approved;

  /*
   * A suggestion can pass structural validation but is not
   * equivalent to user-confirmed asset selection.
   */
  bool asset_selection_confirmed;

  KicadAssetStatus asset_validation_status;

  CopperPinProfileBindIssue *issues;
  size_t issue_count;
} CopperPinProfileBindResult;

/*
 * Binds pending reusable pinout proposals to one selected part.
 *
 * No proposal is approved by this function.
 * No canonical catalogue is modified.
 *
 * Caller must keep the review bundle, PartRecord and asset
 * resolution alive for the result's lifetime.
 */
CopperPinProfileBindStatus
copper_pin_profile_bind(Arena *arena, const PartRecord *part,
                        const KicadPartAssetResolution *assets,
                        const CopperPinReviewBundle *review,
                        const CopperPinProfileBindOptions *options,
                        CopperPinProfileBindResult *out);

const char *
copper_pin_profile_bind_status_name(CopperPinProfileBindStatus status);

#ifdef __cplusplus
}
#endif

#endif
