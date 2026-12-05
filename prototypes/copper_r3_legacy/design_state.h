#ifndef COPPER_DESIGN_STATE_H
#define COPPER_DESIGN_STATE_H

#include "copper_project.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_DESIGN_STATE_PROJECT_ID_HEX 33u
#define COPPER_DESIGN_STATE_SHA256_HEX 65u
#define COPPER_DESIGN_STATE_KEY_MAX 127u
#define COPPER_DESIGN_STATE_TEXT_MAX 1023u
#define COPPER_DESIGN_STATE_TIMESTAMP_MAX 32u

/*
 * Persistent design metadata and engineering evidence manager.
 *
 * The manager owns metadata, dependency records, pipeline state, evidence,
 * and event history. It deliberately does not own runtime Board/Circuit/
 * Topology/MNA/Schematic objects. Existing engineering modules retain their
 * allocation/lifetime rules; the orchestrator registers their artifacts and
 * results here.
 */
typedef struct CopperDesignState {
    void *implementation;
} CopperDesignState;

typedef enum CopperDesignStateStatus {
    COPPER_DESIGN_STATE_OK = 0,
    COPPER_DESIGN_STATE_ERR_ARGUMENT,
    COPPER_DESIGN_STATE_ERR_IO,
    COPPER_DESIGN_STATE_ERR_FORMAT,
    COPPER_DESIGN_STATE_ERR_VERSION,
    COPPER_DESIGN_STATE_ERR_MEMORY,
    COPPER_DESIGN_STATE_ERR_NOT_FOUND,
    COPPER_DESIGN_STATE_ERR_DUPLICATE,
    COPPER_DESIGN_STATE_ERR_NO_CANDIDATE,
    COPPER_DESIGN_STATE_ERR_CANDIDATE_EXISTS,
    COPPER_DESIGN_STATE_ERR_DEPENDENCY,
    COPPER_DESIGN_STATE_ERR_DEPENDENCY_CYCLE,
    COPPER_DESIGN_STATE_ERR_RANGE,
    COPPER_DESIGN_STATE_ERR_CONFLICT
} CopperDesignStateStatus;

typedef struct CopperDesignStateError {
    CopperDesignStateStatus status;
    FsStatus filesystem_status;
    char message[256];
} CopperDesignStateError;

typedef enum CopperArtifactType {
    COPPER_ARTIFACT_OTHER = 0,
    COPPER_ARTIFACT_INTENT,
    COPPER_ARTIFACT_CATALOGUE,
    COPPER_ARTIFACT_RESOLUTION,
    COPPER_ARTIFACT_TOPOLOGY,
    COPPER_ARTIFACT_CIRCUIT,
    COPPER_ARTIFACT_MNA_RESULT,
    COPPER_ARTIFACT_SCHEMATIC,
    COPPER_ARTIFACT_NETLIST,
    COPPER_ARTIFACT_PCB,
    COPPER_ARTIFACT_PHYSICS_RESULT,
    COPPER_ARTIFACT_DFM_RESULT,
    COPPER_ARTIFACT_GERBER,
    COPPER_ARTIFACT_DRILL,
    COPPER_ARTIFACT_REPORT
} CopperArtifactType;

typedef enum CopperArtifactStatus {
    COPPER_ARTIFACT_UNASSESSED = 0,
    COPPER_ARTIFACT_PASS,
    COPPER_ARTIFACT_FAIL,
    COPPER_ARTIFACT_UNVERIFIED,
    COPPER_ARTIFACT_STALE
} CopperArtifactStatus;

typedef enum CopperArtifactFileState {
    COPPER_ARTIFACT_FILE_NOT_TRACKED = 0,
    COPPER_ARTIFACT_FILE_PRESENT,
    COPPER_ARTIFACT_FILE_MISSING,
    COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE
} CopperArtifactFileState;

typedef struct CopperArtifactSpec {
    const char *key;
    CopperArtifactType type;
    const char *path;
    CopperArtifactStatus status;
    const char *const *dependencies;
    size_t dependency_count;
} CopperArtifactSpec;

typedef struct CopperArtifactView {
    const char *key;
    CopperArtifactType type;
    const char *path;
    const char *sha256;
    CopperArtifactStatus status;
    CopperArtifactFileState file_state;
    uint64_t produced_revision;
    const char *const *dependencies;
    size_t dependency_count;
} CopperArtifactView;

typedef enum CopperDesignStateSnapshot {
    COPPER_DESIGN_STATE_COMMITTED = 0,
    COPPER_DESIGN_STATE_CANDIDATE = 1
} CopperDesignStateSnapshot;

/* Ordered pipeline checkpoints for the prompt-to-manufacturing workflow. */
typedef enum CopperPipelineStage {
    COPPER_STAGE_INTENT = 0,
    COPPER_STAGE_RESOLUTION,
    COPPER_STAGE_TOPOLOGY,
    COPPER_STAGE_CIRCUIT,
    COPPER_STAGE_MNA_BASELINE,
    COPPER_STAGE_SCHEMATIC_GENERATION,
    COPPER_STAGE_NETLIST_PARITY,
    COPPER_STAGE_PCB_GENERATION,
    COPPER_STAGE_INITIAL_PHYSICS,
    COPPER_STAGE_DFM_ROUTING,
    COPPER_STAGE_POST_DFM_PHYSICS,
    COPPER_STAGE_POST_LAYOUT_MNA,
    COPPER_STAGE_KICAD_DRC,
    COPPER_STAGE_MANUFACTURING_EXPORT,
    COPPER_STAGE_MANUFACTURING_READBACK,
    COPPER_STAGE_COUNT
} CopperPipelineStage;

typedef enum CopperPipelineStatus {
    COPPER_PIPELINE_NOT_STARTED = 0,
    COPPER_PIPELINE_RUNNING,
    COPPER_PIPELINE_PASS,
    COPPER_PIPELINE_FAIL,
    COPPER_PIPELINE_UNVERIFIED,
    COPPER_PIPELINE_SKIPPED,
    COPPER_PIPELINE_STALE
} CopperPipelineStatus;

typedef struct CopperPipelineStageSpec {
    CopperPipelineStage stage;
    CopperPipelineStatus status;
    const char *summary;
    /* Optional artifact inputs used to produce this stage's result. */
    const char *const *input_artifact_keys;
    size_t input_artifact_count;
} CopperPipelineStageSpec;

typedef struct CopperPipelineStageView {
    CopperPipelineStage stage;
    CopperPipelineStatus status;
    const char *summary;
    uint64_t produced_revision;
    const char *const *input_artifact_keys;
    size_t input_artifact_count;
} CopperPipelineStageView;

typedef enum CopperEvidenceCategory {
    COPPER_EVIDENCE_GENERAL = 0,
    COPPER_EVIDENCE_RESOLUTION,
    COPPER_EVIDENCE_TOPOLOGY,
    COPPER_EVIDENCE_ELECTRICAL,
    COPPER_EVIDENCE_PHYSICS,
    COPPER_EVIDENCE_DFM,
    COPPER_EVIDENCE_CONNECTIVITY,
    COPPER_EVIDENCE_KICAD,
    COPPER_EVIDENCE_MANUFACTURING
} CopperEvidenceCategory;

typedef enum CopperEvidenceSeverity {
    COPPER_EVIDENCE_INFO = 0,
    COPPER_EVIDENCE_WARNING,
    COPPER_EVIDENCE_ERROR,
    COPPER_EVIDENCE_CRITICAL
} CopperEvidenceSeverity;

typedef enum CopperEvidenceVerdict {
    COPPER_EVIDENCE_VERDICT_PASS = 0,
    COPPER_EVIDENCE_VERDICT_FAIL,
    COPPER_EVIDENCE_VERDICT_UNVERIFIED,
    COPPER_EVIDENCE_VERDICT_INFO,
    COPPER_EVIDENCE_VERDICT_STALE
} CopperEvidenceVerdict;

typedef struct CopperEvidenceSpec {
    /* Stable key; recording an existing key replaces that record. */
    const char *key;
    CopperEvidenceCategory category;
    CopperEvidenceSeverity severity;
    CopperEvidenceVerdict verdict;
    const char *subject;             /* e.g. "R1", "VCC/track_42" */
    const char *metric;              /* e.g. "resistance", "clearance" */
    const char *message;             /* human-readable explanation */
    const char *unit;                /* e.g. "ohm", "V", "mm" */
    const char *source_artifact_key; /* optional provenance link */
    bool has_actual;
    double actual;
    bool has_lower_bound;
    double lower_bound;
    bool has_upper_bound;
    double upper_bound;
    bool has_tolerance;
    double tolerance;
} CopperEvidenceSpec;

typedef struct CopperEvidenceView {
    const char *key;
    CopperEvidenceCategory category;
    CopperEvidenceSeverity severity;
    CopperEvidenceVerdict verdict;
    const char *subject;
    const char *metric;
    const char *message;
    const char *unit;
    const char *source_artifact_key;
    bool has_actual;
    double actual;
    bool has_lower_bound;
    double lower_bound;
    bool has_upper_bound;
    double upper_bound;
    bool has_tolerance;
    double tolerance;
    uint64_t produced_revision;
} CopperEvidenceView;

typedef struct CopperDesignEventSpec {
    const char *action;       /* e.g. "board.track_width_changed" */
    const char *actor;        /* "user", "copper", "ai", tool name */
    const char *target;       /* e.g. "TRACK_014" or "pcb" */
    const char *message;
    const char *before_value;
    const char *after_value;
    bool board_update;        /* additionally append to board_updates.txt */
} CopperDesignEventSpec;

typedef struct CopperDesignEventView {
    uint64_t sequence;
    const char *timestamp_utc;
    const char *action;
    const char *actor;
    const char *target;
    const char *message;
    const char *before_value;
    const char *after_value;
    uint64_t revision;
    bool board_update;
} CopperDesignEventView;

typedef struct CopperDesignStateSummary {
    uint64_t revision;
    size_t artifact_count;
    size_t artifact_stale_count;
    size_t artifact_failed_count;
    size_t artifact_unverified_count;
    size_t pipeline_pass_count;
    size_t pipeline_fail_count;
    size_t pipeline_unverified_count;
    size_t pipeline_stale_count;
    size_t evidence_pass_count;
    size_t evidence_fail_count;
    size_t evidence_unverified_count;
    size_t evidence_stale_count;
    size_t evidence_warning_count;
    bool can_commit;
    bool ready_for_manufacturing;
} CopperDesignStateSummary;

/* Open existing project state from .copper/design_state.json. V1 manifests
 * are migrated in memory and rewritten as V2 on the next mutation. */
CopperDesignStateStatus copper_design_state_open(
    CopperDesignState *state, const CopperProject *project,
    bool create_if_missing, CopperDesignStateError *error);
void copper_design_state_close(CopperDesignState *state);

const char *copper_design_state_status_name(CopperDesignStateStatus status);
const char *copper_artifact_type_name(CopperArtifactType type);
const char *copper_artifact_status_name(CopperArtifactStatus status);
const char *copper_artifact_file_state_name(CopperArtifactFileState state);
const char *copper_pipeline_stage_name(CopperPipelineStage stage);
const char *copper_pipeline_status_name(CopperPipelineStatus status);
const char *copper_evidence_category_name(CopperEvidenceCategory category);
const char *copper_evidence_severity_name(CopperEvidenceSeverity severity);
const char *copper_evidence_verdict_name(CopperEvidenceVerdict verdict);

const char *copper_design_state_project_id(const CopperDesignState *state);
const char *copper_design_state_project_root(const CopperDesignState *state);
uint64_t copper_design_state_committed_revision(const CopperDesignState *state);
bool copper_design_state_has_candidate(const CopperDesignState *state);
uint64_t copper_design_state_candidate_revision(const CopperDesignState *state);
CopperDesignStateStatus copper_design_state_set_design_name(
    CopperDesignState *state, const char *design_name,
    CopperDesignStateError *error);
const char *copper_design_state_design_name(const CopperDesignState *state);

/* Candidate snapshots isolate metadata. Caller must stage generated files
 * under candidate-specific paths rather than overwriting committed files. */
CopperDesignStateStatus copper_design_state_create_candidate(
    CopperDesignState *state, uint64_t *out_revision,
    CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_register_artifact(
    CopperDesignState *state, const CopperArtifactSpec *spec,
    CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_set_artifact_status(
    CopperDesignState *state, const char *key, CopperArtifactStatus status,
    CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_invalidate(
    CopperDesignState *state, const char *key, CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_refresh_files(
    CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_commit_candidate(
    CopperDesignState *state, CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_reject_candidate(
    CopperDesignState *state, CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_get_artifact(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    const char *key, CopperArtifactView *out,
    CopperDesignStateError *error);
size_t copper_design_state_artifact_count(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot);
CopperDesignStateStatus copper_design_state_artifact_at(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    size_t index, CopperArtifactView *out, CopperDesignStateError *error);

/* Pipeline management. Mutations apply to the active candidate. A stage can
 * be marked PASS only when its predefined prerequisite stages pass and all
 * declared artifact inputs exist and are not stale/missing/external-changed. */
CopperDesignStateStatus copper_design_state_set_pipeline_stage(
    CopperDesignState *state, const CopperPipelineStageSpec *spec,
    CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_get_pipeline_stage(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    CopperPipelineStage stage, CopperPipelineStageView *out,
    CopperDesignStateError *error);

/* Numeric engineering evidence. Values are serialized with %.17g precision.
 * A source artifact change automatically marks linked evidence STALE. */
CopperDesignStateStatus copper_design_state_record_evidence(
    CopperDesignState *state, const CopperEvidenceSpec *spec,
    CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_get_evidence(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    const char *key, CopperEvidenceView *out,
    CopperDesignStateError *error);
size_t copper_design_state_evidence_count(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot);
CopperDesignStateStatus copper_design_state_evidence_at(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    size_t index, CopperEvidenceView *out, CopperDesignStateError *error);

/* Append-only event ledger. Board events are also written to
 * .copper/history/board_updates.txt for easy inspection. */
CopperDesignStateStatus copper_design_state_record_event(
    CopperDesignState *state, const CopperDesignEventSpec *spec,
    CopperDesignStateError *error);
size_t copper_design_state_event_count(const CopperDesignState *state);
CopperDesignStateStatus copper_design_state_event_at(
    const CopperDesignState *state, size_t index,
    CopperDesignEventView *out, CopperDesignStateError *error);

/* Readiness summary is advisory. Commit is a revision promotion, not a
 * manufacturing release. Manufacturing readiness requires all mandatory
 * pipeline stages and all recorded evidence to be clean. */
CopperDesignStateStatus copper_design_state_get_summary(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    CopperDesignStateSummary *out, CopperDesignStateError *error);
CopperDesignStateStatus copper_design_state_write_report(
    const CopperDesignState *state, CopperDesignStateSnapshot snapshot,
    const char *output_path, CopperDesignStateError *error);

const char *copper_design_state_manifest_path(const CopperDesignState *state);
const char *copper_design_state_history_path(const CopperDesignState *state);
const char *copper_design_state_board_history_path(const CopperDesignState *state);

#ifdef __cplusplus
}
#endif
#endif /* COPPER_DESIGN_STATE_H */
