#ifndef COPPER_DESIGN_PIPELINE_H
#define COPPER_DESIGN_PIPELINE_H

#include "design_intent.h"
#include "design_state.h"
#include "engineering_loop.h"
#include "intent_resolver.h"
#include "netlist_verify.h"
#include "part_companion_verify.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_DESIGN_PIPELINE_MAX_MODEL_PINS 4u

typedef enum CopperDesignPipelineStatus {
  COPPER_DESIGN_PIPELINE_OK = 0,
  COPPER_DESIGN_PIPELINE_PARTIAL,
  COPPER_DESIGN_PIPELINE_REJECTED,
  COPPER_DESIGN_PIPELINE_ERR_ARGUMENT,
  COPPER_DESIGN_PIPELINE_ERR_MEMORY,
  COPPER_DESIGN_PIPELINE_ERR_INTENT,
  COPPER_DESIGN_PIPELINE_ERR_RESOLUTION,
  COPPER_DESIGN_PIPELINE_ERR_TOPOLOGY,
  COPPER_DESIGN_PIPELINE_ERR_CIRCUIT,
  COPPER_DESIGN_PIPELINE_ERR_SIMULATION,
  COPPER_DESIGN_PIPELINE_ERR_STATE
} CopperDesignPipelineStatus;

typedef enum CopperDesignPipelineIssueSeverity {
  COPPER_PIPELINE_ISSUE_INFO = 0,
  COPPER_PIPELINE_ISSUE_WARNING,
  COPPER_PIPELINE_ISSUE_ERROR
} CopperDesignPipelineIssueSeverity;

typedef struct CopperDesignPipelineIssue {
  CopperDesignPipelineIssueSeverity severity;
  const char *code;
  const char *reference;
  const char *message;
} CopperDesignPipelineIssue;

/*
 * Explicit model template for sources and active devices.
 *
 * Exactly one or both selectors may be supplied. If both are supplied, both
 * must match. A model_id selector matches the intent component's explicit
 * model_id; when that is absent, the resolved PartRecord.model_id is used.
 * The pin_numbers array is in CircuitElement terminal order: n1, n2, n3, n4.
 * No pin order is inferred by the pipeline.
 *
 * When use_intent_value is true, the component's `value` is parsed using the
 * CircuitElement kind (e.g. "5V", "250mA", "10k", "4.7uF"). Otherwise the
 * supplied element.value_si and source settings are used unchanged.
 */
typedef struct CopperDesignPipelineModelTemplate {
  const char *reference;
  const char *model_id;
  CircuitElement element;
  const char *pin_numbers[COPPER_DESIGN_PIPELINE_MAX_MODEL_PINS];
  size_t pin_count;
  bool use_intent_value;
} CopperDesignPipelineModelTemplate;

typedef struct CopperDesignPipelineOptions {
  const DesignCatalogueView *catalogues;
  size_t catalogue_count;
  const char *intent_source_path; /* optional: hash/register the input JSON in
                                     Design State */

  const KicadAssetRoots *asset_roots;
  bool check_kicad_assets;
  bool require_symbol;
  bool require_footprint;
  bool require_verified_identity;
  /* Optional R2 electrical netlist verification. */
  bool verify_netlist;
  /* If true, omission of the verifier is never treated as electrical PASS. */
  bool require_netlist_verification;
  const CopperNetlistVerifyOptions *netlist_verify_options;

  const CopperDesignPipelineModelTemplate *model_templates;
  size_t model_template_count;

  /* Optional overrides for the existing engineering loop and MNA solver. */
  const EngineeringLoopOptions *engineering_options;

  /* Optional project state integration. When non-NULL, an active candidate
   * revision must already exist. The pipeline records runtime artifacts,
   * checkpoints, node voltages, requirements and solver diagnostics. */
  CopperDesignState *design_state;
} CopperDesignPipelineOptions;

typedef struct CopperDesignPipelineRequirement {
  const char *name;
  const char *type;
  const char *net;
  const char *unit;
  bool supported;
  bool evaluated;
  bool passed;
  double target_si;
  double tolerance_si;
  double actual_si;
  double absolute_error_si;
} CopperDesignPipelineRequirement;

typedef struct CopperDesignPipelineResult {
  CopperDesignPipelineStatus status;
  const CopperDesignIntent *intent;
  const char *intent_source_path;
  CopperDesignIntent parsed_intent;
  CopperDesignIntentError intent_error;
  CopperIntentResolution resolution;
  CopperTopology topology;
  CopperNetlistVerifyResult netlist_verification;
  EngineeringComponentBinding *bindings;
  size_t binding_count;
  EngineeringLoopResult engineering;
  CopperDesignPipelineRequirement *requirements;
  size_t requirement_count;
  CopperDesignPipelineIssue *issues;
  size_t issue_count;
  size_t issue_capacity;
  bool intent_parsed;
  bool resolution_complete;
  bool topology_available;
  bool topology_complete;
  bool netlist_verification_available;
  bool netlist_verification_passed;
  bool bindings_complete;
  bool electrical_ready;
  bool requirements_evaluated;
  bool requirements_passed;
  bool pcb_assets_verified;
  PartCompanionVerifyResult companion_verification;

  bool companion_verification_available;
  bool companion_connectivity_passed;
  bool companion_placement_verified;
} CopperDesignPipelineResult;

const char *
copper_design_pipeline_status_name(CopperDesignPipelineStatus status);

/* Parse, resolve, synthesize topology, construct supported circuit bindings,
 * run the existing engineering/MNA loop, and evaluate supported DC
 * requirements. All generated runtime objects are owned by `arena`.
 * Catalogue records and optional KiCad roots must outlive the result. In
 * copper_design_pipeline_run(), the caller's typed intent must also outlive
 * the result. run_json() copies the parsed intent structure into the result
 * arena. Explicit model pin strings are copied into that arena.
 */
CopperDesignPipelineStatus
copper_design_pipeline_run(Arena *arena, const CopperDesignIntent *intent,
                           const CopperDesignPipelineOptions *options,
                           CopperDesignPipelineResult *out);

CopperDesignPipelineStatus
copper_design_pipeline_run_json(Arena *arena, const char *json,
                                size_t json_length,
                                const CopperDesignPipelineOptions *options,
                                CopperDesignPipelineResult *out);

/* Format a complete human-readable report. The returned string is arena-owned.
 */
char *copper_design_pipeline_report_to_text(
    Arena *arena, const CopperDesignPipelineResult *result, size_t *out_length);

#ifdef __cplusplus
}
#endif
#endif
