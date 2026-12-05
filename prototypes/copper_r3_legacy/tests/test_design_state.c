#include "copper_project.h"
#include "design_state.h"
#include "filesystem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures = 0;

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", message, __LINE__); \
        ++failures; \
    } \
} while (0)

static void print_error(const CopperDesignStateError *error) {
    if (error != NULL && error->status != COPPER_DESIGN_STATE_OK &&
        error->message[0] != '\0')
        fprintf(stderr, "design_state: %s [%s]\n", error->message,
                copper_design_state_status_name(error->status));
}

static bool write_text(const char *path, const char *text) {
    return fs_write_file_atomic_replace(path, text, strlen(text)) == FS_OK;
}


static void test_expanded_manager(const char *base) {
    CopperProject project;
    CopperProjectCreateOptions options;
    CopperProjectError project_error;
    CopperDesignState state = {0}, reopened = {0};
    CopperDesignStateError error = {0};
    Arena arena;
    char intent_path[FS_PATH_MAX], board_path[FS_PATH_MAX], report_path[FS_PATH_MAX];
    uint64_t candidate_revision = 0u;
    memset(&project, 0, sizeof(project));
    memset(&options, 0, sizeof(options));
    options.parent_directory = base;
    options.project_name = "ExpandedStateTest";
    options.create_copper_workspace = true;
    arena_init(&arena, 4096u);
    CHECK(copper_project_create(&arena, &options, &project, &project_error) ==
          COPPER_PROJECT_OK, "create expanded manager project");
    CHECK(copper_design_state_open(&state, &project, true, &error) ==
          COPPER_DESIGN_STATE_OK, "open expanded design state");
    CHECK(copper_design_state_set_design_name(&state, "Power Distribution Board", &error) ==
          COPPER_DESIGN_STATE_OK, "set persistent design name");
    CHECK(copper_design_state_create_candidate(&state, &candidate_revision, &error) ==
          COPPER_DESIGN_STATE_OK, "create expanded candidate");

    CHECK(fs_path_join(intent_path, sizeof(intent_path), project.root_dir,
                       "design_intent.json") == FS_OK, "make intent artifact path");
    CHECK(fs_path_join(board_path, sizeof(board_path), project.root_dir,
                       "board.kicad_pcb") == FS_OK, "make pcb artifact path");
    CHECK(write_text(intent_path, "{\"design\":\"power distribution\"}\n"),
          "write intent artifact file");
    CHECK(write_text(board_path, "(kicad_pcb (version 20241229))\n"),
          "write placeholder board artifact file");

    const char *dep_intent[] = {"intent"};
    const char *dep_resolution[] = {"resolution"};
    const char *dep_topology[] = {"topology"};
    const char *dep_circuit[] = {"circuit"};
    const char *dep_schematic[] = {"schematic", "topology"};
    const char *dep_topology_resolution[] = {"topology", "resolution"};
    const char *dep_pcb[] = {"pcb"};
    const char *dep_pcb_physics[] = {"pcb", "physics.initial"};
    const char *dep_dfm[] = {"dfm", "pcb"};
    const char *dep_mna_post[] = {"mna.baseline", "physics.post"};
    const char *dep_drc[] = {"drc", "mna.post", "netlist"};
    const char *dep_gerbers_drill[] = {"gerbers", "drill"};

#define REGISTER_ARTIFACT(key_, type_, path_, deps_, count_) do { \
    CopperArtifactSpec spec_ = {key_, type_, path_, COPPER_ARTIFACT_PASS, deps_, count_}; \
    CopperDesignStateStatus status_ = copper_design_state_register_artifact(&state, &spec_, &error); \
    CHECK(status_ == COPPER_DESIGN_STATE_OK, "register expanded artifact: " key_); \
    if (status_ != COPPER_DESIGN_STATE_OK) print_error(&error); \
} while (0)
    REGISTER_ARTIFACT("intent", COPPER_ARTIFACT_INTENT, "design_intent.json", NULL, 0u);
    REGISTER_ARTIFACT("resolution", COPPER_ARTIFACT_RESOLUTION, NULL, dep_intent, 1u);
    REGISTER_ARTIFACT("topology", COPPER_ARTIFACT_TOPOLOGY, NULL, dep_resolution, 1u);
    REGISTER_ARTIFACT("circuit", COPPER_ARTIFACT_CIRCUIT, NULL, dep_topology, 1u);
    REGISTER_ARTIFACT("mna.baseline", COPPER_ARTIFACT_MNA_RESULT, NULL, dep_circuit, 1u);
    REGISTER_ARTIFACT("schematic", COPPER_ARTIFACT_SCHEMATIC, NULL, dep_topology_resolution, 2u);
    REGISTER_ARTIFACT("netlist", COPPER_ARTIFACT_NETLIST, NULL, dep_schematic, 2u);
    REGISTER_ARTIFACT("pcb", COPPER_ARTIFACT_PCB, "board.kicad_pcb", dep_topology_resolution, 2u);
    REGISTER_ARTIFACT("physics.initial", COPPER_ARTIFACT_PHYSICS_RESULT, NULL, dep_pcb, 1u);
    REGISTER_ARTIFACT("dfm", COPPER_ARTIFACT_DFM_RESULT, NULL, dep_pcb_physics, 2u);
    REGISTER_ARTIFACT("physics.post", COPPER_ARTIFACT_PHYSICS_RESULT, NULL, dep_dfm, 2u);
    REGISTER_ARTIFACT("mna.post", COPPER_ARTIFACT_MNA_RESULT, NULL, dep_mna_post, 2u);
    REGISTER_ARTIFACT("drc", COPPER_ARTIFACT_REPORT, NULL, dep_schematic, 2u);
    REGISTER_ARTIFACT("gerbers", COPPER_ARTIFACT_GERBER, NULL, dep_drc, 3u);
    REGISTER_ARTIFACT("drill", COPPER_ARTIFACT_DRILL, NULL, dep_pcb, 1u);
    REGISTER_ARTIFACT("readback", COPPER_ARTIFACT_REPORT, NULL, dep_gerbers_drill, 2u);
#undef REGISTER_ARTIFACT

    const struct {
        CopperPipelineStage stage;
        const char *summary;
        const char *const *inputs;
        size_t input_count;
    } stages[] = {
        {COPPER_STAGE_INTENT, "User intent parsed and validated", (const char *const[]) {"intent"}, 1u},
        {COPPER_STAGE_RESOLUTION, "All references resolved", (const char *const[]) {"resolution"}, 1u},
        {COPPER_STAGE_TOPOLOGY, "Logical topology complete", (const char *const[]) {"topology"}, 1u},
        {COPPER_STAGE_CIRCUIT, "Circuit model generated", (const char *const[]) {"circuit"}, 1u},
        {COPPER_STAGE_MNA_BASELINE, "DC operating point converged", (const char *const[]) {"mna.baseline"}, 1u},
        {COPPER_STAGE_SCHEMATIC_GENERATION, "Native schematic generated", (const char *const[]) {"schematic"}, 1u},
        {COPPER_STAGE_NETLIST_PARITY, "KiCad netlist matches logical topology", (const char *const[]) {"netlist"}, 1u},
        {COPPER_STAGE_PCB_GENERATION, "Native PCB generated", (const char *const[]) {"pcb"}, 1u},
        {COPPER_STAGE_INITIAL_PHYSICS, "Initial conductor model evaluated", (const char *const[]) {"physics.initial"}, 1u},
        {COPPER_STAGE_DFM_ROUTING, "Fabrication constraints applied", (const char *const[]) {"dfm"}, 1u},
        {COPPER_STAGE_POST_DFM_PHYSICS, "Post-DFM physics passed", (const char *const[]) {"physics.post"}, 1u},
        {COPPER_STAGE_POST_LAYOUT_MNA, "Post-layout MNA completed", (const char *const[]) {"mna.post"}, 1u},
        {COPPER_STAGE_KICAD_DRC, "KiCad DRC passed", (const char *const[]) {"drc"}, 1u},
        {COPPER_STAGE_MANUFACTURING_EXPORT, "Gerber and drill files exported", (const char *const[]) {"gerbers", "drill"}, 2u},
        {COPPER_STAGE_MANUFACTURING_READBACK, "Manufacturing outputs read back", (const char *const[]) {"readback"}, 1u}
    };
    CopperPipelineStageSpec blocked = {COPPER_STAGE_RESOLUTION, COPPER_PIPELINE_PASS,
                                       "premature", NULL, 0u};
    CHECK(copper_design_state_set_pipeline_stage(&state, &blocked, &error) ==
          COPPER_DESIGN_STATE_ERR_CONFLICT,
          "pipeline prevents resolution before intent stage passes");
    for (size_t i = 0; i < sizeof(stages) / sizeof(stages[0]); ++i) {
        CopperPipelineStageSpec spec = {stages[i].stage, COPPER_PIPELINE_PASS,
            stages[i].summary, stages[i].inputs, stages[i].input_count};
        CopperDesignStateStatus status = copper_design_state_set_pipeline_stage(&state, &spec, &error);
        CHECK(status == COPPER_DESIGN_STATE_OK, "set pipeline stage PASS");
        if (status != COPPER_DESIGN_STATE_OK) print_error(&error);
    }

    CopperEvidenceSpec resistance = {
        "physics.track.vcc.001", COPPER_EVIDENCE_PHYSICS, COPPER_EVIDENCE_INFO,
        COPPER_EVIDENCE_VERDICT_PASS, "VCC/track_001", "track_resistance",
        "Calculated from copper resistivity, segment length, width and thickness.",
        "ohm", "pcb", true, 0.0123456789012345, true, 0.0,
        true, 0.020, true, 0.001};
    CHECK(copper_design_state_record_evidence(&state, &resistance, &error) ==
          COPPER_DESIGN_STATE_OK, "record numeric physics evidence");
    CopperEvidenceSpec unverified = {
        "physics.zone.vcc", COPPER_EVIDENCE_PHYSICS, COPPER_EVIDENCE_WARNING,
        COPPER_EVIDENCE_VERDICT_UNVERIFIED, "VCC/zone_01", "zone_resistance",
        "Copper-zone extraction is not supported in this version.", "ohm", "pcb",
        false, 0.0, false, 0.0, false, 0.0, false, 0.0};
    CHECK(copper_design_state_record_evidence(&state, &unverified, &error) ==
          COPPER_DESIGN_STATE_OK, "record explicit unverified evidence");
    CopperDesignStateSummary summary;
    CHECK(copper_design_state_get_summary(&state, COPPER_DESIGN_STATE_CANDIDATE,
          &summary, &error) == COPPER_DESIGN_STATE_OK, "read candidate readiness summary");
    CHECK(!summary.ready_for_manufacturing,
          "unverified physics evidence blocks manufacturing readiness");
    unverified.verdict = COPPER_EVIDENCE_VERDICT_PASS;
    unverified.message = "Copper zone extracted and checked.";
    CHECK(copper_design_state_record_evidence(&state, &unverified, &error) ==
          COPPER_DESIGN_STATE_OK, "update evidence after verification");
    CHECK(copper_design_state_get_summary(&state, COPPER_DESIGN_STATE_CANDIDATE,
          &summary, &error) == COPPER_DESIGN_STATE_OK && summary.ready_for_manufacturing,
          "all pipeline stages and evidence enable manufacturing readiness");

    CopperDesignEventSpec board_event = {
        "board.track_width.changed", "copper", "TRACK_001",
        "Track widened to meet the electrical and fabrication constraint.",
        "0.25 mm", "0.30 mm", true};
    CHECK(copper_design_state_record_event(&state, &board_event, &error) ==
          COPPER_DESIGN_STATE_OK, "record board modification event");
    CHECK(copper_design_state_event_count(&state) == 1u, "event is in ledger");
    CHECK(copper_design_state_board_history_path(&state) != NULL &&
          fs_file_exists(copper_design_state_board_history_path(&state)),
          "board update history text file created");
    CHECK(fs_path_join(report_path, sizeof(report_path), project.reports_dir,
                       "design_state_report.txt") == FS_OK, "make report path");
    CHECK(copper_design_state_write_report(&state, COPPER_DESIGN_STATE_CANDIDATE,
          report_path, &error) == COPPER_DESIGN_STATE_OK, "write expanded TXT report");
    void *report_data = NULL;
    size_t report_size = 0u;
    CHECK(fs_read_file(report_path, &report_data, &report_size) == FS_OK,
          "read generated report");
    if (report_data != NULL) {
        CHECK(strstr((const char *)report_data, "0.0123456789012345") != NULL,
              "report preserves high-precision engineering number");
        CHECK(strstr((const char *)report_data, "manufacturing_readback") != NULL,
              "report contains pipeline stages");
        CHECK(strstr((const char *)report_data, "TRACK_001") != NULL,
              "report contains event history");
    }
    free(report_data);

    CopperEvidenceView evidence_view;
    CHECK(copper_design_state_get_evidence(&state, COPPER_DESIGN_STATE_CANDIDATE,
          "physics.track.vcc.001", &evidence_view, &error) == COPPER_DESIGN_STATE_OK &&
          evidence_view.has_actual && evidence_view.actual == 0.0123456789012345,
          "query evidence and raw numeric values");
    CHECK(copper_design_state_commit_candidate(&state, &error) == COPPER_DESIGN_STATE_OK,
          "commit expanded engineering snapshot");
    CHECK(copper_design_state_committed_revision(&state) == candidate_revision,
          "expanded manager commits pipeline and evidence revision");

    copper_design_state_close(&state);
    CHECK(copper_design_state_open(&reopened, &project, false, &error) ==
          COPPER_DESIGN_STATE_OK, "reopen expanded persisted state");
    CHECK(strcmp(copper_design_state_design_name(&reopened),
                 "Power Distribution Board") == 0,
          "design name persists");
    CopperPipelineStageView stage_view;
    CHECK(copper_design_state_get_pipeline_stage(&reopened, COPPER_DESIGN_STATE_COMMITTED,
          COPPER_STAGE_MANUFACTURING_READBACK, &stage_view, &error) ==
          COPPER_DESIGN_STATE_OK && stage_view.status == COPPER_PIPELINE_PASS,
          "pipeline checkpoint persists across reopen");
    CHECK(copper_design_state_evidence_count(&reopened, COPPER_DESIGN_STATE_COMMITTED) == 2u,
          "engineering evidence persists across reopen");
    CHECK(copper_design_state_event_count(&reopened) == 1u,
          "event ledger persists across reopen");

    CHECK(copper_design_state_create_candidate(&reopened, &candidate_revision, &error) ==
          COPPER_DESIGN_STATE_OK, "create candidate for invalidation test");
    CHECK(copper_design_state_invalidate(&reopened, "pcb", &error) ==
          COPPER_DESIGN_STATE_OK, "invalidate PCB root artifact");
    CHECK(copper_design_state_get_pipeline_stage(&reopened, COPPER_DESIGN_STATE_CANDIDATE,
          COPPER_STAGE_POST_DFM_PHYSICS, &stage_view, &error) == COPPER_DESIGN_STATE_OK &&
          stage_view.status == COPPER_PIPELINE_STALE,
          "PCB modification invalidates downstream physics stage");
    CHECK(copper_design_state_get_evidence(&reopened, COPPER_DESIGN_STATE_CANDIDATE,
          "physics.track.vcc.001", &evidence_view, &error) == COPPER_DESIGN_STATE_OK &&
          evidence_view.verdict == COPPER_EVIDENCE_VERDICT_STALE,
          "PCB modification invalidates linked physics evidence");
    CHECK(copper_design_state_reject_candidate(&reopened, &error) ==
          COPPER_DESIGN_STATE_OK, "reject invalidated candidate");
    CHECK(copper_design_state_get_summary(&reopened, COPPER_DESIGN_STATE_COMMITTED,
          &summary, &error) == COPPER_DESIGN_STATE_OK && summary.ready_for_manufacturing,
          "rejected candidate leaves committed readiness intact");

    copper_design_state_close(&reopened);
    arena_destroy(&arena);
}

static void test_v1_manifest_migration(const char *base) {
    CopperProject project;
    CopperProjectCreateOptions options;
    CopperProjectError project_error;
    CopperDesignState state = {0};
    CopperDesignStateError error = {0};
    Arena arena;
    memset(&project, 0, sizeof(project)); memset(&options, 0, sizeof(options));
    options.parent_directory = base; options.project_name = "LegacyStateTest";
    options.create_copper_workspace = true;
    arena_init(&arena, 4096u);
    CHECK(copper_project_create(&arena, &options, &project, &project_error) ==
          COPPER_PROJECT_OK, "create legacy migration project");
    CHECK(copper_design_state_open(&state, &project, true, &error) ==
          COPPER_DESIGN_STATE_OK, "create state for migration fixture");
    char state_path[FS_PATH_MAX];
    CHECK(strlen(copper_design_state_manifest_path(&state)) < sizeof(state_path),
          "capture design state path");
    snprintf(state_path, sizeof(state_path), "%s", copper_design_state_manifest_path(&state));
    copper_design_state_close(&state);
    const char *legacy =
        "{\"schema\":\"copper.design-state\",\"schema_version\":1,"
        "\"project_id\":\"0123456789abcdef0123456789abcdef\","
        "\"next_revision\":1,\"committed_revision\":0,"
        "\"candidate_open\":false,\"candidate_revision\":0,"
        "\"candidate_parent_revision\":0,\"committed_artifacts\":[],"
        "\"candidate_artifacts\":[]}\n";
    CHECK(fs_write_file_atomic_replace(state_path, legacy, strlen(legacy)) == FS_OK,
          "write V1 design-state manifest fixture");
    CHECK(copper_design_state_open(&state, &project, false, &error) ==
          COPPER_DESIGN_STATE_OK, "load V1 manifest for migration");
    CHECK(copper_design_state_set_design_name(&state, "Migrated Design", &error) ==
          COPPER_DESIGN_STATE_OK, "mutate V1 manifest to V2");
    void *manifest = NULL; size_t manifest_size = 0u;
    CHECK(fs_read_file(copper_design_state_manifest_path(&state), &manifest,
          &manifest_size) == FS_OK, "read migrated manifest");
    if (manifest != NULL) {
        CHECK(strstr((const char *)manifest, "\"schema_version\":2") != NULL,
              "legacy V1 manifest is rewritten as V2");
    }
    free(manifest);
    copper_design_state_close(&state);
    arena_destroy(&arena);
}

int main(void) {
    char cwd[FS_PATH_MAX];
    char base[FS_PATH_MAX];
    CopperProject project;
    CopperProjectCreateOptions create_options;
    CopperProjectError project_error;
    CopperDesignState state = {0};
    CopperDesignState reopened = {0};
    CopperDesignStateError error;
    char input_path[FS_PATH_MAX];
    uint64_t candidate_revision = 0u;
    CopperArtifactView view;
    const char *topology_deps[] = {"intent"};
    const char *mna_deps[] = {"topology"};
    FsStatus fs_status;

    memset(&project, 0, sizeof(project));
    memset(&create_options, 0, sizeof(create_options));
    memset(&project_error, 0, sizeof(project_error));
    memset(&error, 0, sizeof(error));

    fs_status = fs_get_current_directory(cwd, sizeof(cwd));
    CHECK(fs_status == FS_OK, "get current directory");
    if (fs_status != FS_OK) return 1;
    int n = snprintf(base, sizeof(base), "%s/design_state_test_%lld",
                     cwd, (long long)time(NULL));
    CHECK(n > 0 && (size_t)n < sizeof(base), "build test directory path");
    if (n <= 0 || (size_t)n >= sizeof(base)) return 1;
    fs_status = fs_create_directories(base);
    CHECK(fs_status == FS_OK || fs_status == FS_ERR_ALREADY_EXISTS,
          "create test directory");

    create_options.parent_directory = base;
    create_options.project_name = "StateManagerTest";
    create_options.create_copper_workspace = true;
    Arena project_arena;
    arena_init(&project_arena, 4096u);
    CopperProjectStatus project_status = copper_project_create(
        &project_arena, &create_options, &project, &project_error);
    CHECK(project_status == COPPER_PROJECT_OK, "create Copper test project");
    if (project_status != COPPER_PROJECT_OK) {
        fprintf(stderr, "project create failed: %s\n",
                project_error.message != NULL ? project_error.message : "unknown");
        arena_destroy(&project_arena);
        return 1;
    }

    CHECK(copper_design_state_open(&state, &project, true, &error) ==
          COPPER_DESIGN_STATE_OK, "initialize design state");
    print_error(&error);
    CHECK(copper_design_state_committed_revision(&state) == 0u,
          "initial committed revision is zero");
    CHECK(copper_design_state_project_id(&state) != NULL &&
          strlen(copper_design_state_project_id(&state)) == 32u,
          "project state id has 32 hex characters");

    CHECK(copper_design_state_create_candidate(&state, &candidate_revision,
          &error) == COPPER_DESIGN_STATE_OK, "create candidate revision");
    CHECK(candidate_revision == 1u, "first candidate is revision one");

    CHECK(fs_path_join(input_path, sizeof(input_path), project.root_dir,
                       "intent.json") == FS_OK, "make intent path");
    CHECK(write_text(input_path, "{\"design\":\"initial\"}\n"),
          "write test intent file");

    CopperArtifactSpec intent = {
        "intent", COPPER_ARTIFACT_INTENT, "intent.json",
        COPPER_ARTIFACT_UNASSESSED, NULL, 0u};
    CopperArtifactSpec topology = {
        "topology", COPPER_ARTIFACT_TOPOLOGY, NULL,
        COPPER_ARTIFACT_PASS, topology_deps, 1u};
    CopperArtifactSpec mna = {
        "mna", COPPER_ARTIFACT_MNA_RESULT, NULL,
        COPPER_ARTIFACT_PASS, mna_deps, 1u};

    CHECK(copper_design_state_register_artifact(&state, &intent, &error) ==
          COPPER_DESIGN_STATE_OK, "register intent artifact");
    print_error(&error);
    CHECK(copper_design_state_register_artifact(&state, &topology, &error) ==
          COPPER_DESIGN_STATE_OK, "register topology artifact");
    print_error(&error);
    CHECK(copper_design_state_register_artifact(&state, &mna, &error) ==
          COPPER_DESIGN_STATE_OK, "register MNA evidence");
    print_error(&error);

    CHECK(copper_design_state_get_artifact(&state,
          COPPER_DESIGN_STATE_CANDIDATE, "mna", &view, &error) ==
          COPPER_DESIGN_STATE_OK && view.status == COPPER_ARTIFACT_PASS,
          "MNA result starts as PASS");

    CHECK(copper_design_state_commit_candidate(&state, &error) ==
          COPPER_DESIGN_STATE_OK, "commit first candidate");
    print_error(&error);
    CHECK(copper_design_state_committed_revision(&state) == 1u,
          "first candidate promoted to committed revision one");
    CHECK(!copper_design_state_has_candidate(&state), "candidate cleared after commit");

    CHECK(copper_design_state_create_candidate(&state, &candidate_revision,
          &error) == COPPER_DESIGN_STATE_OK, "create second candidate");
    CHECK(candidate_revision == 2u, "second candidate gets revision two");
    CHECK(write_text(input_path, "{\"design\":\"updated\"}\n"),
          "modify intent file");
    CHECK(copper_design_state_register_artifact(&state, &intent, &error) ==
          COPPER_DESIGN_STATE_OK, "re-register modified intent");
    print_error(&error);
    CHECK(copper_design_state_get_artifact(&state,
          COPPER_DESIGN_STATE_CANDIDATE, "topology", &view, &error) ==
          COPPER_DESIGN_STATE_OK && view.status == COPPER_ARTIFACT_STALE,
          "intent change stales topology");
    CHECK(copper_design_state_get_artifact(&state,
          COPPER_DESIGN_STATE_CANDIDATE, "mna", &view, &error) ==
          COPPER_DESIGN_STATE_OK && view.status == COPPER_ARTIFACT_STALE,
          "intent change stales transitive MNA dependent");
    CHECK(copper_design_state_register_artifact(&state, &mna, &error) ==
          COPPER_DESIGN_STATE_ERR_CONFLICT,
          "do not allow PASS evidence from a stale dependency");
    CHECK(copper_design_state_commit_candidate(&state, &error) ==
          COPPER_DESIGN_STATE_ERR_CONFLICT,
          "do not commit a candidate containing stale artifacts");
    CHECK(copper_design_state_reject_candidate(&state, &error) ==
          COPPER_DESIGN_STATE_OK, "reject second candidate");
    /* Candidate metadata is isolated; its referenced file is not copied. Restore
       the committed input before reopening to test an unchanged committed set. */
    CHECK(write_text(input_path, "{\"design\":\"initial\"}\n"),
          "restore committed intent file after candidate rejection");
    CHECK(copper_design_state_committed_revision(&state) == 1u,
          "reject leaves committed revision unchanged");

    CHECK(copper_design_state_open(&reopened, &project, false, &error) ==
          COPPER_DESIGN_STATE_OK, "reopen persisted state");
    print_error(&error);
    CHECK(strcmp(copper_design_state_project_id(&state),
                 copper_design_state_project_id(&reopened)) == 0,
          "project id survives reopen");
    CHECK(copper_design_state_get_artifact(&reopened,
          COPPER_DESIGN_STATE_COMMITTED, "mna", &view, &error) ==
          COPPER_DESIGN_STATE_OK && view.status == COPPER_ARTIFACT_PASS,
          "committed MNA evidence survives candidate rejection and reopen");

    CHECK(copper_design_state_create_candidate(&reopened, &candidate_revision,
          &error) == COPPER_DESIGN_STATE_OK, "create candidate for crash/reopen test");
    copper_design_state_close(&reopened);
    CHECK(copper_design_state_open(&reopened, &project, false, &error) ==
          COPPER_DESIGN_STATE_OK, "reopen with a persisted candidate");
    CHECK(copper_design_state_has_candidate(&reopened) &&
          copper_design_state_candidate_revision(&reopened) == candidate_revision,
          "active candidate survives reopen");
    CHECK(copper_design_state_reject_candidate(&reopened, &error) ==
          COPPER_DESIGN_STATE_OK, "reject reopened candidate");

    CHECK(write_text(input_path, "{\"design\":\"external edit\"}\n"),
          "externally modify committed intent");
    CHECK(copper_design_state_refresh_files(&reopened,
          COPPER_DESIGN_STATE_COMMITTED, &error) == COPPER_DESIGN_STATE_OK,
          "refresh detects external file modification");
    print_error(&error);
    CHECK(copper_design_state_get_artifact(&reopened,
          COPPER_DESIGN_STATE_COMMITTED, "intent", &view, &error) ==
          COPPER_DESIGN_STATE_OK &&
          view.file_state == COPPER_ARTIFACT_FILE_EXTERNAL_CHANGE &&
          view.status == COPPER_ARTIFACT_STALE,
          "externally changed input is marked stale and external-change");
    CHECK(copper_design_state_get_artifact(&reopened,
          COPPER_DESIGN_STATE_COMMITTED, "mna", &view, &error) ==
          COPPER_DESIGN_STATE_OK && view.status == COPPER_ARTIFACT_STALE,
          "external input change stales downstream MNA result");

    CHECK(copper_design_state_create_candidate(&reopened, &candidate_revision,
          &error) == COPPER_DESIGN_STATE_OK, "create candidate after reopen");
    const char *cycle_deps[] = {"mna"};
    CopperArtifactSpec topology_cycle = {
        "topology", COPPER_ARTIFACT_TOPOLOGY, NULL,
        COPPER_ARTIFACT_UNASSESSED, cycle_deps, 1u};
    CHECK(copper_design_state_register_artifact(&reopened, &topology_cycle, &error) ==
          COPPER_DESIGN_STATE_ERR_DEPENDENCY_CYCLE,
          "reject dependency cycle");

    CHECK(copper_design_state_manifest_path(&reopened) != NULL &&
          fs_file_exists(copper_design_state_manifest_path(&reopened)),
          "manifest exists");
    CHECK(copper_design_state_history_path(&reopened) != NULL &&
          fs_file_exists(copper_design_state_history_path(&reopened)),
          "text history exists");

    copper_design_state_close(&state);
    copper_design_state_close(&reopened);
    arena_destroy(&project_arena);
    (void)fs_remove_tree(base);

    test_expanded_manager(base);
    test_v1_manifest_migration(base);

    if (failures != 0) {
        fprintf(stderr, "%d design-state test(s) failed.\n", failures);
        return 1;
    }
    printf("Design state manager tests passed.\n");
    return 0;
}
