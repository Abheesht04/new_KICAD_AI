#ifndef COPPER_PIN_REVIEW_H
#define COPPER_PIN_REVIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperPinEvidenceKind {
  COPPER_PIN_EVIDENCE_CSV_ROW = 0,
  COPPER_PIN_EVIDENCE_CATALOGUE,
  COPPER_PIN_EVIDENCE_KICAD_SYMBOL,
  COPPER_PIN_EVIDENCE_KICAD_FOOTPRINT,
  COPPER_PIN_EVIDENCE_KICAD_NETLIST,
  COPPER_PIN_EVIDENCE_DATASHEET,
  COPPER_PIN_EVIDENCE_HEURISTIC,
  COPPER_PIN_EVIDENCE_MODEL_SUGGESTION,
  COPPER_PIN_EVIDENCE_USER_ENTRY
} CopperPinEvidenceKind;

typedef enum CopperPinReviewState {
  COPPER_PIN_REVIEW_PENDING = 0,
  COPPER_PIN_REVIEW_APPROVED,
  COPPER_PIN_REVIEW_REJECTED
} CopperPinReviewState;

typedef enum CopperPinMappingScope {
  COPPER_PIN_MAPPING_SCOPE_UNSPECIFIED = 0,
  COPPER_PIN_MAPPING_SCOPE_PART_DEFINITION,
  COPPER_PIN_MAPPING_SCOPE_COMPONENT_INSTANCE
} CopperPinMappingScope;

typedef struct CopperPinEvidence {
  CopperPinEvidenceKind kind;

  /* Original input identity. */
  const char *source_path;
  const char *source_sha256;

  /* CSV row is 1-based. Zero means not applicable. */
  size_t source_row;

  /* Relevant source field/header and original value. */
  const char *source_field;
  const char *raw_value;
} CopperPinEvidence;

/*
 * A claim about the physical mapping of a logical terminal.
 *
 * This is NOT a net assignment.
 */
typedef struct CopperPinMappingProposal {
  const char *reference;
  const char *logical_terminal;

  const char *symbol_pin;
  bool has_symbol_unit;
  uint32_t symbol_unit;
  bool has_body_style;
  uint32_t body_style;

  const char *footprint_pad;

  const CopperPinEvidence *evidence;
  size_t evidence_count;

  CopperPinReviewState review_state;
  const char *reviewed_by;
  const char *review_note;

  /*
   * PART_DEFINITION:
   *   Reusable pinout attached to a selected catalogue part.
   *
   * COMPONENT_INSTANCE:
   *   Mapping claim specifically about a reference such as U1.
   */
  CopperPinMappingScope scope;

  /* Optional exact component identity selectors. */
  const char *part_id;
  const char *manufacturer;
  const char *mpn;

  /* Package applicability. */
  const char *package;
  const char *package_variant;

  /* Datasheet-oriented information retained as evidence/context. */
  const char *datasheet_pin_name;
  const char *board_use_candidate;
} CopperPinMappingProposal;

typedef enum CopperNetProposalKind {
  COPPER_NET_PROPOSAL_ASSIGN_NET = 0,
  COPPER_NET_PROPOSAL_NO_CONNECT
} CopperNetProposalKind;

/*
 * A claim about electrical connectivity.
 *
 * NO_CONNECT is a separate explicit proposal; a missing net is
 * never interpreted as a no-connect declaration.
 */
typedef struct CopperNetProposal {
  const char *reference;
  const char *symbol_pin;

  CopperNetProposalKind kind;
  const char *net_name;

  const CopperPinEvidence *evidence;
  size_t evidence_count;

  CopperPinReviewState review_state;
  const char *reviewed_by;
  const char *review_note;

  /* Optional semantics carried into CopperIntentNet on commit. */
  const char *purpose;
  bool net_name_generated;
} CopperNetProposal;

typedef struct CopperPinReviewBundle {
  CopperPinMappingProposal *mapping_proposals;
  size_t mapping_proposal_count;

  CopperNetProposal *net_proposals;
  size_t net_proposal_count;

  bool source_files_unchanged;
  bool all_proposals_reviewed;
} CopperPinReviewBundle;

#ifdef __cplusplus
}
#endif

#endif
