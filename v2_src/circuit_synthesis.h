
#ifndef COPPER_CIRCUIT_SYNTHESIS_H
#define COPPER_CIRCUIT_SYNTHESIS_H

#include "arena.h"
#include "kicad_assets.h"
#include "part_catalogue.h"
#include "pin_review.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_CIRCUIT_SYNTHESIS_VERSION 1u

typedef struct CopperCircuitPinRef {
  const char *reference;

  /*
   * Use logical_terminal when the circuit model refers to
   * functional names such as VIN, GND, OUT, ANODE or CATHODE.
   *
   * Use symbol_pin when an exact KiCad symbol pin is known.
   * Both may be supplied; when both exist they must agree.
   */
  const char *logical_terminal;
  const char *symbol_pin;

  bool has_symbol_unit;
  uint32_t symbol_unit;

  bool has_body_style;
  uint32_t body_style;
} CopperCircuitPinRef;

typedef struct CopperCircuitComponentBinding {
  const char *reference;

  /* Optional catalogue record containing logical pin mappings. */
  const PartRecord *part;

  /* Actual effective pin inventory from the selected KiCad symbol. */
  const KicadSymbolPin *effective_symbol_pins;
  size_t effective_symbol_pin_count;

  bool symbol_pin_inventory_complete;

  /*
   * Descriptive functional information supplied by the
   * intent interpreter. It does not control pin matching.
   */
  const char *function_id;
  const char *functional_role;
} CopperCircuitComponentBinding;

typedef struct CopperCircuitEvidence {
  CopperPinEvidenceKind kind;

  const char *source_path;
  const char *source_sha256;
  size_t source_row;

  const char *source_field;
  const char *raw_value;
} CopperCircuitEvidence;

/*
 * This is a SAME-NET constraint:
 *
 *     endpoint_a <-> endpoint_b
 *
 * The constraint is not itself an approved connection.
 * Its evidence is copied into the generated pending proposals.
 */
typedef struct CopperCircuitSameNetConstraint {
  CopperCircuitPinRef endpoint_a;
  CopperCircuitPinRef endpoint_b;

  /*
   * Optional explicit net name and semantic purpose.
   * Constraints with the same explicit net name are merged.
   */
  const char *net_name;
  const char *purpose;

  CopperCircuitEvidence evidence;

  const char *description;
} CopperCircuitSameNetConstraint;

typedef struct CopperCircuitNoConnectConstraint {
  CopperCircuitPinRef endpoint;
  CopperCircuitEvidence evidence;
  const char *description;
} CopperCircuitNoConnectConstraint;

typedef struct CopperCircuitFunctionalGraph {
  uint32_t version;

  CopperCircuitComponentBinding *components;
  size_t component_count;

  CopperCircuitSameNetConstraint *same_net_constraints;
  size_t same_net_constraint_count;

  CopperCircuitNoConnectConstraint *no_connect_constraints;
  size_t no_connect_constraint_count;

  /*
   * Set by the caller after validating all source-file hashes.
   * This module does not pretend to verify external files itself.
   */
  bool sources_unchanged;
} CopperCircuitFunctionalGraph;

typedef enum CopperCircuitSynthesisStatus {
  COPPER_CIRCUIT_SYNTHESIS_OK = 0,
  COPPER_CIRCUIT_SYNTHESIS_PARTIAL,

  COPPER_CIRCUIT_SYNTHESIS_ERR_ARGUMENT,
  COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY,
  COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT
} CopperCircuitSynthesisStatus;

typedef enum CopperCircuitSynthesisIssueCode {
  COPPER_CIRCUIT_ISSUE_COMPONENT_NOT_FOUND = 0,
  COPPER_CIRCUIT_ISSUE_COMPONENT_AMBIGUOUS,
  COPPER_CIRCUIT_ISSUE_PIN_INVENTORY_INCOMPLETE,
  COPPER_CIRCUIT_ISSUE_PIN_NOT_FOUND,
  COPPER_CIRCUIT_ISSUE_PIN_AMBIGUOUS,
  COPPER_CIRCUIT_ISSUE_TERMINAL_NOT_FOUND,
  COPPER_CIRCUIT_ISSUE_TERMINAL_AMBIGUOUS,
  COPPER_CIRCUIT_ISSUE_TERMINAL_PIN_CONFLICT,
  COPPER_CIRCUIT_ISSUE_SELF_CONNECTION,
  COPPER_CIRCUIT_ISSUE_NET_NAME_CONFLICT,
  COPPER_CIRCUIT_ISSUE_NO_CONNECT_CONFLICT,
  COPPER_CIRCUIT_ISSUE_DUPLICATE_NO_CONNECT,
  COPPER_CIRCUIT_ISSUE_SINGLE_ENDPOINT_NET,
  COPPER_CIRCUIT_ISSUE_SOURCE_EVIDENCE_MISSING,
  COPPER_CIRCUIT_ISSUE_UNASSIGNED_TERMINAL
} CopperCircuitSynthesisIssueCode;

typedef struct CopperCircuitSynthesisIssue {
  CopperCircuitSynthesisIssueCode code;
  const char *reference;
  const char *pin;
  const char *net_name;
  const char *message;
} CopperCircuitSynthesisIssue;

typedef struct CopperCircuitSynthesizedNet {
  const char *name;
  const char *purpose;

  size_t endpoint_count;

  bool name_generated;
  bool conflicted;
} CopperCircuitSynthesizedNet;

typedef struct CopperCircuitSynthesisOptions {
  const char *generated_net_prefix;

  /* Singleton nets are normally retained but marked partial. */
  bool reject_single_endpoint_nets;
} CopperCircuitSynthesisOptions;

typedef struct CopperCircuitSynthesisResult {
  CopperCircuitSynthesisStatus status;

  /* All generated proposals remain PENDING. */
  CopperNetProposal *proposals;
  size_t proposal_count;

  CopperCircuitSynthesizedNet *nets;
  size_t net_count;

  CopperCircuitSynthesisIssue *issues;
  size_t issue_count;

  size_t constraints_read;
  size_t constraints_resolved;
  size_t constraints_rejected;

  size_t no_connects_read;
  size_t no_connects_resolved;
  size_t effective_pins_examined;
  size_t unassigned_pin_count;

  bool constraints_complete;
  bool pin_coverage_complete;
  bool sources_unchanged;
  bool all_proposals_reviewed;
  bool connectivity_complete;
} CopperCircuitSynthesisResult;

/*
 * Deterministic synthesis:
 *
 * 1. Resolve functional terminals to effective KiCad symbol pins.
 * 2. Merge same-net relationships using union-find.
 * 3. Merge explicitly identical net names.
 * 4. Detect conflicting names and no-connect declarations.
 * 5. Produce pending CopperNetProposal objects.
 *
 * The input graph, component catalogue records and pin inventories
 * must outlive the call. Output memory belongs to `arena`.
 *
 * No existing CopperDesignIntent or CopperTopology is modified.
 */
CopperCircuitSynthesisStatus
copper_circuit_synthesize(Arena *arena,
                          const CopperCircuitFunctionalGraph *graph,
                          const CopperCircuitSynthesisOptions *options,
                          CopperCircuitSynthesisResult *out);

/* Attach generated pending proposals to an existing review bundle.
 * Existing mapping proposals are preserved. Existing net proposals are not
 * overwritten; the function returns false if the target already has them. */
bool copper_circuit_synthesis_attach_review_bundle(
    const CopperCircuitSynthesisResult *result,
    CopperPinReviewBundle *bundle);

const char *
copper_circuit_synthesis_status_name(CopperCircuitSynthesisStatus status);

const char *
copper_circuit_synthesis_issue_name(CopperCircuitSynthesisIssueCode code);

#ifdef __cplusplus
}
#endif

#endif
