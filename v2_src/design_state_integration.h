#ifndef COPPER_DESIGN_STATE_INTEGRATION_H
#define COPPER_DESIGN_STATE_INTEGRATION_H

#include "copper_r3_kicad_adapter.h"
#include "design_state.h"
#include "engineering_loop.h"
#include "r5_kicad_drc.h"
#include "topology.h"

/*
 * Captures a completed R3 -> R4 build into the same Design State
 * candidate that received the R3 pipeline checkpoints.
 *
 * R3 must already have captured:
 *   intent, resolution, topology, circuit and MNA baseline.
 *
 * R4 capture registers:
 *   compiler intent, schematic, PCB, project, generation manifest,
 *   preserved R3 source and adapter report.
 *
 * External KiCad validation, routing, PCB physics and manufacturing
 * remain explicitly UNVERIFIED or SKIPPED.
 */
typedef struct CopperDesignStateR3KicadRun {
  const CopperR3PipelineResult *pipeline;
  const CopperR3KicadAdapterResult *adapter;
} CopperDesignStateR3KicadRun;

CopperDesignStateStatus
copper_design_state_capture_r3_kicad_run(CopperDesignState *state,
                                         const CopperDesignStateR3KicadRun *run,
                                         CopperDesignStateError *error);

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CopperDesignStateEngineeringRun {
  const char *schematic_path;
  const char *netlist_path;
  const char *catalogue_path;
  const char *board_path; /* optional */
  const char *rules_path; /* optional */
  const char *design_json_path;
  const char *engineering_report_path;
  const CopperTopology *topology;
  bool topology_complete;
  const EngineeringLoopResult *result;
} CopperDesignStateEngineeringRun;

/*
 * Capture one completed legacy engineering-loop invocation into the active
 * candidate. The function registers file hashes, runtime artifacts and raw
 * numeric evidence. It deliberately does not mark the prompt-to-manufacturing
 * pipeline checkpoints PASS: this invocation consumes an existing schematic
 * and netlist and does not execute AI intent structuring, generated KiCad
 * output, PCB physics extraction, post-layout MNA or manufacturing export.
 *
 * Caller owns candidate creation/commit/reject and CopperDesignState lifetime.
 */
CopperDesignStateStatus copper_design_state_capture_engineering_run(
    CopperDesignState *state, const CopperDesignStateEngineeringRun *run,
    CopperDesignStateError *error);

CopperDesignStateStatus copper_design_state_capture_r5_drc(
    CopperDesignState *state, const R5KicadDrcReport *report,
    const char *drc_artifact_key, const char *command_artifact_key,
    bool command_scope_verified, CopperDesignStateError *error);

#ifdef __cplusplus
}
#endif
#endif /* COPPER_DESIGN_STATE_INTEGRATION_H */
