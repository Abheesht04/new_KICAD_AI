#ifndef COPPER_R3_PIPELINE_H
#define COPPER_R3_PIPELINE_H

#include "copper_r3.h"
#include "design_pipeline.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperR3Verdict {
  COPPER_R3_VERDICT_PASS = 0,
  COPPER_R3_VERDICT_FAIL,
  COPPER_R3_VERDICT_UNVERIFIED
} CopperR3Verdict;

typedef struct CopperR3Evaluation {
  const char *id;
  const char *kind;
  const char *subject;
  const char *canonical_unit;
  CopperR3Verdict verdict;
  bool has_actual;
  double actual_minimum;
  double actual_maximum;
  bool has_minimum;
  bool has_maximum;
  double required_minimum;
  double required_maximum;
  const char *message;
} CopperR3Evaluation;

typedef struct CopperR3PipelineResult {
  CopperR3Readiness readiness;
  CopperDesignPipelineStatus pipeline_status;
  CopperDesignPipelineResult pipeline;
  CopperR3Evaluation *requirements;
  size_t requirement_count;
  CopperR3Evaluation *constraints;
  size_t constraint_count;
  size_t pass_count;
  size_t fail_count;
  size_t unverified_count;
  bool pipeline_executed;
  bool design_adapted;
} CopperR3PipelineResult;

/* Run the complete R3 gate, apply supported constraints to a private copy of
 * the embedded design intent, execute the existing deterministic Copper
 * pipeline, evaluate supported R3 checks, and append R3 evidence to Design
 * State when configured. `intent` and all borrowed catalogue/options data
 * must remain alive for the call. Result-owned arrays use `arena`. */
CopperR3Status copper_r3_pipeline_run(
    Arena *arena, const CopperR3Intent *intent,
    const CopperDesignPipelineOptions *pipeline_options,
    CopperR3PipelineResult *out);

/* Trusted application/UI entrypoints. These append immutable Design State
 * events before changing the caller's in-memory R3 intent. A candidate
 * revision must be open. State transitions are one-way from PROPOSED and
 * unresolved respectively. */
CopperR3Status copper_r3_assumption_set_state(
    CopperR3Intent *intent, const char *assumption_id,
    CopperR3AssumptionState new_state, const char *actor,
    CopperDesignState *design_state, CopperR3Error *error);

CopperR3Status copper_r3_clarification_resolve(
    Arena *arena, CopperR3Intent *intent, const char *clarification_id,
    const char *resolution, const char *actor,
    CopperDesignState *design_state, CopperR3Error *error);

/* Reapply persisted R3 decision events after reparsing the original R3 JSON.
 * This restores assumption decisions and clarification resolutions without
 * trusting state claims made by an AI-generated JSON document. */
CopperR3Status copper_r3_replay_design_state_events(
    CopperR3Intent *intent, const CopperDesignState *design_state,
    CopperDesignStateSnapshot snapshot, CopperR3Error *error);

const char *copper_r3_verdict_name(CopperR3Verdict verdict);

#ifdef __cplusplus
}
#endif
#endif
