#ifndef COPPER_DESIGN_INTENT_H
#define COPPER_DESIGN_INTENT_H

#include "fab_rules.h"
#include "json_extractor.h"
#include "part_catalogue.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_DESIGN_INTENT_SCHEMA "copper.design-intent"
#define COPPER_DESIGN_INTENT_VERSION 1u

typedef enum CopperDesignIntentStatus {
  COPPER_INTENT_OK = 0,
  COPPER_INTENT_ERR_ARGUMENT,
  COPPER_INTENT_ERR_JSON,
  COPPER_INTENT_ERR_SCHEMA,
  COPPER_INTENT_ERR_VERSION,
  COPPER_INTENT_ERR_TYPE,
  COPPER_INTENT_ERR_RANGE,
  COPPER_INTENT_ERR_DUPLICATE,
  COPPER_INTENT_ERR_MEMORY,
  COPPER_INTENT_ERR_CONFLICT
} CopperDesignIntentStatus;

typedef struct CopperIntentRatingConstraint {
  PartRatingName name;
  PartRatingBound bound;
  PartRatingUnit unit;
  int64_t minimum_value;
  int64_t maximum_value;
  bool required;
} CopperIntentRatingConstraint;

typedef struct CopperIntentComponent {
  const char *reference;
  const char *uuid;
  const char *value;
  const char *part_id;
  const char *kind;
  const char *manufacturer;
  const char *mpn;
  const char *package;
  const char *symbol_id;
  const char *footprint_id;
  const char *model_id;
  const char *description;
  const char *search_text;
  CopperIntentRatingConstraint *rating_constraints;
  size_t rating_constraint_count;
  bool require_verified_identity;
} CopperIntentComponent;

typedef struct CopperIntentNet {
  const char *name;
  const char *code;
  const char *net_class;

  /*
   * R2.7: semantic purpose of the net.
   * power, ground, signal, analog, digital,
   * clock or differential.
   */
  const char *purpose;

  /*
   * Optional external source declaration.
   * The reference/pin must occur in the connections
   * array and must belong to this exact net.
   */
  bool has_source;
  const char *source_kind;
  const char *source_reference;
  const char *source_pin;
  const char *source_description;

  /*
   * This must represent explicit user confirmation.
   * AI-generated intent should leave it false.
   */
  bool source_user_confirmed;

} CopperIntentNet;

typedef struct CopperIntentConnection {
  const char *reference;
  const char *pin;
  const char *net;
} CopperIntentConnection;

typedef struct CopperIntentNoConnect {
  const char *reference;
  const char *pin;
} CopperIntentNoConnect;

typedef struct CopperIntentRequirement {
  const char *type;
  const char *name;
  const char *net;
  const char *target;
  const char *unit;
  const char *tolerance;
  const char *description;
} CopperIntentRequirement;

typedef enum CopperIntentDfmSource {
  COPPER_INTENT_DFM_EXPLICIT = 0,
  COPPER_INTENT_DFM_DEFAULT_PROFILE,
  COPPER_INTENT_DFM_MERGED_DEFAULTS
} CopperIntentDfmSource;

enum {
  COPPER_DFM_DEFAULT_PROFILE = 1u << 0,
  COPPER_DFM_DEFAULT_FABRICATOR = 1u << 1,
  COPPER_DFM_DEFAULT_BOARD_TYPE = 1u << 2,
  COPPER_DFM_DEFAULT_LAYER_COUNT = 1u << 3,
  COPPER_DFM_DEFAULT_COPPER_WEIGHT = 1u << 4,
  COPPER_DFM_DEFAULT_THICKNESS = 1u << 5,
  COPPER_DFM_DEFAULT_EDGE_TYPE = 1u << 6,
  COPPER_DFM_DEFAULT_MASK_COLOR = 1u << 7,
  COPPER_DFM_DEFAULT_RULES = 1u << 8,
  COPPER_DFM_DEFAULT_MATERIAL = 1u << 9
};

typedef struct CopperIntentDfm {
  const char *profile_id;
  const char *fabricator;
  const char *board_type;
  const char *material;
  uint32_t layer_count;
  uint32_t copper_oz_x10;
  int64_t board_thickness_nm;
  int64_t preferred_track_width_nm;
  int64_t preferred_clearance_nm;
  int64_t preferred_via_diameter_nm;
  int64_t preferred_via_drill_nm;
  int64_t min_board_dimension_nm;
  int64_t min_board_thickness_nm;
  int64_t max_board_thickness_nm;
  const char *edge_type;
  const char *soldermask_color;
  const char *mask_color_class; /* standard or black_white for fab rules */
  bool profile_capabilities_applicable;
  bool fabrication_rules_applied;
  bool check_same_net_clearance;
  int64_t min_track_width_nm;
  int64_t min_clearance_nm;
  int64_t min_drill_nm;
  int64_t min_via_diameter_nm;
  int64_t min_via_drill_nm;
  int64_t min_pth_annular_ring_nm;
  int64_t min_via_annular_ring_nm;
  int64_t min_npth_drill_nm;
  int64_t min_hole_to_hole_via_nm;
  int64_t min_hole_to_hole_pad_nm;
  int64_t min_smd_pad_size_nm;
  int64_t min_pad_to_pad_diffnet_nm;
  int64_t min_pad_to_track_nm;
  int64_t min_viahole_to_track_nm;
  int64_t min_pth_to_track_nm;
  int64_t min_npth_to_track_nm;
  int64_t min_plated_slot_width_nm;
  int64_t min_unplated_slot_width_nm;
  int64_t min_mask_opening_to_trace_nm;
  int64_t min_copper_to_edge_nm;
  int64_t min_soldermask_bridge_nm;
  int64_t min_silkscreen_line_nm;
  int64_t min_silkscreen_text_height_nm;
  int64_t min_silkscreen_to_pad_nm;
  int64_t recommended_npth_pad_ring_nm;
  CopperIntentDfmSource source;
  uint32_t defaulted_fields;
  const char *source_url;
  const char *retrieved;
} CopperIntentDfm;

typedef struct CopperDesignIntent {
  uint32_t schema_version;
  const char *design_id;
  const char *name;
  const char *description;
  CopperIntentComponent *components;
  size_t component_count;
  CopperIntentNet *nets;
  size_t net_count;
  CopperIntentConnection *connections;
  size_t connection_count;
  CopperIntentNoConnect *no_connects;
  size_t no_connect_count;
  CopperIntentRequirement *requirements;
  size_t requirement_count;
  CopperIntentDfm dfm;
  bool dfm_was_supplied;
  bool complete;
} CopperDesignIntent;

typedef struct CopperDesignIntentError {
  CopperDesignIntentStatus status;
  size_t item_index;
  const char *field;
  const char *message;
  CopperJsonError json_error;
} CopperDesignIntentError;

const char *copper_design_intent_status_name(CopperDesignIntentStatus status);
/* Applies a matching, freshness-checked fabricator ruleset to all DFM minima.
 * Explicit minima in the intent are preserved; missing minima are filled from
 * data. The ruleset must match dfm.profile_id and dfm.fabricator. */
CopperDesignIntentStatus
copper_design_intent_apply_fab_rules(CopperDesignIntent *intent,
                                     const FabRuleSet *rules,
                                     CopperDesignIntentError *error);

CopperDesignIntentStatus
copper_design_intent_parse(Arena *arena, const char *json, size_t json_length,
                           CopperDesignIntent *out,
                           CopperDesignIntentError *error);

/* Mark a parsed external source as user-confirmed. This mutates only the typed
 * intent and must be called by trusted application/UI code after explicit
 * user approval; the JSON parser never accepts a true confirmation claim. */
bool copper_design_intent_confirm_external_source(
    CopperDesignIntent *intent, const char *net_name,
    const char *reference, const char *pin);

#ifdef __cplusplus
}
#endif
#endif
