#ifndef COPPER_INTENT_RESOLVER_H
#define COPPER_INTENT_RESOLVER_H

#include "design_intent.h"
#include "design_resolver.h"
#include "kicad_asset_resolver.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperIntentResolveStatus {
  COPPER_INTENT_RESOLVE_OK = 0,
  COPPER_INTENT_RESOLVE_PARTIAL,
  COPPER_INTENT_RESOLVE_NOT_FOUND,
  COPPER_INTENT_RESOLVE_ERR_ARGUMENT,
  COPPER_INTENT_RESOLVE_ERR_MEMORY
} CopperIntentResolveStatus;

typedef enum CopperIntentResolveIssueCode {
  COPPER_INTENT_ISSUE_PART_NOT_FOUND = 0,
  COPPER_INTENT_ISSUE_PART_AMBIGUOUS,
  COPPER_INTENT_ISSUE_PART_INCOMPLETE,
  COPPER_INTENT_ISSUE_ASSET_UNAVAILABLE,
  COPPER_INTENT_ISSUE_PIN_MAP_INCOMPLETE,
  COPPER_INTENT_ISSUE_UNKNOWN_REFERENCE,
  COPPER_INTENT_ISSUE_UNKNOWN_NET,
  COPPER_INTENT_ISSUE_UNKNOWN_PIN,
  COPPER_INTENT_ISSUE_DFM_DEFAULTED,
  COPPER_INTENT_ISSUE_DFM_PROFILE_UNVERIFIED,
  COPPER_INTENT_ISSUE_DFM_RULES_NOT_LOADED,
  COPPER_INTENT_ISSUE_PIN_MAP_UNAVAILABLE,
  COPPER_INTENT_ISSUE_DUPLICATE_PIN_ASSIGNMENT,
  COPPER_INTENT_ISSUE_NO_CONNECT_UNKNOWN_REFERENCE,
  COPPER_INTENT_ISSUE_NO_CONNECT_PIN_MAP_UNAVAILABLE,
  COPPER_INTENT_ISSUE_NO_CONNECT_UNKNOWN_PIN,
  COPPER_INTENT_ISSUE_NO_CONNECT_CONNECTION_CONFLICT,
  COPPER_INTENT_ISSUE_NO_CONNECT_DUPLICATE
} CopperIntentResolveIssueCode;

typedef enum CopperResolvedPinMappingState {
  COPPER_RESOLVED_PIN_MAP_UNRESOLVED = 0,

  /* Supplied in the catalogue and checked against KiCad assets. */
  COPPER_RESOLVED_PIN_MAP_ASSET_VERIFIED,

  /* Same symbol pin number and footprint pad number.
     Valid candidate, but not manufacturer-verified. */
  COPPER_RESOLVED_PIN_MAP_NUMBER_MATCH_UNVERIFIED,

  /* Catalogue supplied an explicit but invalid mapping. */
  COPPER_RESOLVED_PIN_MAP_INVALID,

  /* Multiple mappings or symbol identities remain possible. */
  COPPER_RESOLVED_PIN_MAP_AMBIGUOUS,

  /* Symbol pin exists, but no physical pad candidate exists. */
  COPPER_RESOLVED_PIN_MAP_MISSING_PAD
} CopperResolvedPinMappingState;

typedef struct CopperResolvedPin {
  const char *number;
  const char *name;
  const char *electrical_type;

  const char *footprint_pad;

  bool has_symbol_unit;
  uint32_t symbol_unit;

  bool has_body_style;
  uint32_t body_style;

  CopperResolvedPinMappingState mapping_state;

  const PartPinElectricalSpec *electrical_spec;

} CopperResolvedPin;

typedef struct CopperIntentResolvedComponent {
  const CopperIntentComponent *intent;
  DesignResolveStatus part_status;
  DesignResolveResult part_result;
  const DesignResolveCandidate *selected;
  KicadAssetStatus asset_status;
  KicadPartAssetResolution assets;
  bool logical_pin_inventory_complete;
  bool footprint_pad_mapping_complete;
  bool pin_map_complete;
  bool usable_for_topology;
  bool assets_checked;
  bool assets_resolved;

  /*
   * Effective pin inventory produced by catalogue data
   * and/or resolved KiCad symbol assets.
   */
  CopperResolvedPin *resolved_pins;
  size_t resolved_pin_count;

  bool pin_inventory_from_kicad;
  bool pin_pad_candidates_complete;

} CopperIntentResolvedComponent;

typedef struct CopperIntentResolveIssue {
  CopperIntentResolveIssueCode code;
  const char *reference;
  const char *pin;
  const char *net;
  const char *message;
} CopperIntentResolveIssue;

typedef struct CopperIntentResolverOptions {
  const DesignCatalogueView *catalogues;
  size_t catalogue_count;
  const KicadAssetRoots *asset_roots;
  bool check_kicad_assets;
  bool require_symbol;
  bool require_footprint;
  bool require_model;
  bool require_verified_identity;
} CopperIntentResolverOptions;

typedef struct CopperIntentResolution {
  CopperIntentResolveStatus status;
  CopperIntentResolvedComponent *components;
  size_t component_count;
  CopperIntentResolveIssue *issues;
  size_t issue_count;
  bool all_parts_resolved;
  bool all_connections_resolved;
  bool all_no_connects_resolved;

  /* Asset verification is deliberately separate from logical topology.
   * all_assets_resolved is false when checking was not requested; callers
   * must inspect all_assets_checked before interpreting the result. */
  bool asset_check_requested;
  bool all_assets_checked;
  bool all_assets_resolved;

  /* Logical parts, pin inventories, pad mappings and assignments are valid.
   * This does not mean KiCad assets or DFM/manufacturing are verified. */
  bool usable_for_topology;
  bool dfm_profile_assumed;
  bool dfm_profile_applicable;
  bool dfm_rules_applied;
  size_t issue_capacity;
  size_t dropped_issue_count;
} CopperIntentResolution;

const char *copper_intent_resolve_status_name(CopperIntentResolveStatus status);
const char *copper_intent_resolve_issue_name(CopperIntentResolveIssueCode code);
CopperIntentResolveStatus
copper_intent_resolve(Arena *arena, const CopperDesignIntent *intent,
                      const CopperIntentResolverOptions *options,
                      CopperIntentResolution *out);

#ifdef __cplusplus
}
#endif

#endif
