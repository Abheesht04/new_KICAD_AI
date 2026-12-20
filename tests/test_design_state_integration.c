#include "copper_project.h"
#include "design_state.h"
#include "design_state_integration.h"
#include "filesystem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures = 0;
#define CHECK(c, m) do { if (!(c)) { \
    fprintf(stderr, "FAIL: %s (line %d)\n", (m), __LINE__); ++failures; \
} } while (0)

static bool write_text(const char *path, const char *text) {
    return fs_write_file_atomic_replace(path, text, strlen(text)) == FS_OK;
}

static bool join(char out[FS_PATH_MAX], const char *root, const char *name) {
    return fs_path_join(out, FS_PATH_MAX, root, name) == FS_OK;
}

int main(void) {
    char cwd[FS_PATH_MAX], base[FS_PATH_MAX];
    CHECK(fs_get_current_directory(cwd, sizeof(cwd)) == FS_OK, "get working directory");
    int written = snprintf(base, sizeof(base), "%s/design_state_integration_%lld",
                           cwd, (long long)time(NULL));
    CHECK(written > 0 && (size_t)written < sizeof(base), "build test root");
    CHECK(fs_create_directories(base) == FS_OK, "create test root");

    Arena arena;
    arena_init(&arena, 8192u);
    CopperProject project;
    CopperProjectCreateOptions create_options;
    CopperProjectError project_error;
    memset(&create_options, 0, sizeof(create_options));
    create_options.parent_directory = base;
    create_options.project_name = "IntegrationProject";
    create_options.create_copper_workspace = true;
    CHECK(copper_project_create(&arena, &create_options, &project, &project_error) ==
          COPPER_PROJECT_OK, "create project");

    char netlist_path[FS_PATH_MAX], catalogue_path[FS_PATH_MAX];
    char rules_path[FS_PATH_MAX], json_path[FS_PATH_MAX], report_path[FS_PATH_MAX];
    CHECK(join(netlist_path, project.root_dir, "design.kicad_net"), "netlist path");
    CHECK(join(catalogue_path, project.root_dir, "catalogue.parts"), "catalogue path");
    CHECK(join(rules_path, project.root_dir, "rules.rules"), "rules path");
    CHECK(join(json_path, project.root_dir, "engineering.json"), "json path");
    CHECK(join(report_path, project.reports_dir, "engineering.txt"), "report path");
    CHECK(write_text(netlist_path, "(export (version \"E\"))\n"), "write netlist fixture");
    CHECK(write_text(catalogue_path, "(parts)\n"), "write catalogue fixture");
    CHECK(write_text(rules_path, "(rules)\n"), "write rules fixture");
    CHECK(write_text(json_path, "{\"schema\":\"copper.engineering-result\"}\n"), "write result fixture");
    CHECK(write_text(report_path, "Copper engineering report fixture\n"), "write report fixture");

    CopperDesignState state = {0};
    CopperDesignStateError state_error = {0};
    CHECK(copper_design_state_open(&state, &project, true, &state_error) ==
          COPPER_DESIGN_STATE_OK, "open design state");
    uint64_t candidate_revision = 0u;
    CHECK(copper_design_state_create_candidate(&state, &candidate_revision,
          &state_error) == COPPER_DESIGN_STATE_OK, "create candidate");

    CopperTopologyNet nets[1];
    memset(nets, 0, sizeof(nets));
    nets[0].name = "VCC";
    CopperTopology topology;
    memset(&topology, 0, sizeof(topology));
    topology.nets = nets;
    topology.net_count = 1u;
    topology.complete = true;

    CircuitElement elements[2];
    memset(elements, 0, sizeof(elements));
    elements[0].kind = CIRCUIT_VOLTAGE_SOURCE;
    elements[0].reference = "V1";
    elements[0].n1 = 1u;
    elements[0].n2 = 0u;
    elements[1].kind = CIRCUIT_RESISTOR;
    elements[1].reference = "R1";
    elements[1].n1 = 1u;
    elements[1].n2 = 0u;
    double node_voltages[2] = {0.0, 5.0};
    double element_currents[2] = {-0.005, 0.005};
    uint32_t net_nodes[1] = {1u};
    EngineeringComponentStress stress[1];
    memset(stress, 0, sizeof(stress));
    stress[0].reference = "R1";
    stress[0].voltage_v = 5.0;
    stress[0].current_a = 0.005;
    stress[0].power_w = 0.025;
    stress[0].has_voltage = true;
    stress[0].has_current = true;
    stress[0].has_power = true;
    stress[0].voltage_status = ENGINEERING_FINDING_PASS;
    stress[0].current_status = ENGINEERING_FINDING_PASS;
    stress[0].power_status = ENGINEERING_FINDING_PASS;

    EngineeringLoopResult result;
    memset(&result, 0, sizeof(result));
    result.status = ENGINEERING_LOOP_OK;
    result.circuit_built = true;
    result.circuit.elements = elements;
    result.circuit.element_count = 2u;
    result.simulation_attempted = true;
    result.simulation_converged = true;
    result.simulation_status = MNA_OK;
    result.operating_point.node_voltage_count = 2u;
    result.operating_point.node_voltages_v = node_voltages;
    result.operating_point.element_current_count = 2u;
    result.operating_point.element_currents_a = element_currents;
    result.operating_point.iterations = 4u;
    result.operating_point.max_delta_v = 1e-10;
    result.operating_point.scaled_residual = 1e-12;
    result.operating_point.gmin_used_s = 1e-12;
    result.net_nodes = net_nodes;
    result.net_node_count = 1u;
    result.stresses = stress;
    result.stress_count = 1u;
    result.dfm_attempted = true;

    CopperDesignStateEngineeringRun run;
    memset(&run, 0, sizeof(run));
    run.schematic_path = project.schematic_file;
    run.netlist_path = netlist_path;
    run.catalogue_path = catalogue_path;
    run.board_path = project.board_file;
    run.rules_path = rules_path;
    run.design_json_path = json_path;
    run.engineering_report_path = report_path;
    run.topology = &topology;
    run.topology_complete = true;
    run.result = &result;

    CopperDesignStateStatus capture = copper_design_state_capture_engineering_run(
        &state, &run, &state_error);
    CHECK(capture == COPPER_DESIGN_STATE_OK, "capture engineering run");
    if (capture != COPPER_DESIGN_STATE_OK)
        fprintf(stderr, "capture error: %s (%s)\n", state_error.message,
                copper_design_state_status_name(capture));

    CopperArtifactView artifact;
    CHECK(copper_design_state_get_artifact(&state, COPPER_DESIGN_STATE_CANDIDATE,
          "engineering.result_json", &artifact, &state_error) ==
          COPPER_DESIGN_STATE_OK && artifact.file_state == COPPER_ARTIFACT_FILE_PRESENT,
          "register and hash engineering JSON output");
    CopperEvidenceView evidence;
    CHECK(copper_design_state_get_evidence(&state, COPPER_DESIGN_STATE_CANDIDATE,
          "mna.node.000001.voltage", &evidence, &state_error) ==
          COPPER_DESIGN_STATE_OK && evidence.has_actual && evidence.actual == 5.0,
          "capture mapped MNA node voltage with raw number");
    CHECK(copper_design_state_get_evidence(&state, COPPER_DESIGN_STATE_CANDIDATE,
          "mna.element.000001.current", &evidence, &state_error) ==
          COPPER_DESIGN_STATE_OK && evidence.has_actual && evidence.actual == 0.005,
          "capture element current");

    CopperDesignStateSummary summary;
    CHECK(copper_design_state_get_summary(&state, COPPER_DESIGN_STATE_CANDIDATE,
          &summary, &state_error) == COPPER_DESIGN_STATE_OK,
          "read candidate summary");
    CHECK(!summary.ready_for_manufacturing,
          "manufacturing remains blocked while pipeline and PCB physics are unverified");
    CHECK(summary.pipeline_stale_count == 0u,
          "first-time artifact registration leaves unexecuted pipeline stages NOT_STARTED, not STALE");

    CopperDesignEventView event;
    size_t event_count = copper_design_state_event_count(&state);
    CHECK(event_count > 0u, "engineering capture records an event");
    if (event_count > 0u) {
        CHECK(copper_design_state_event_at(&state, event_count - 1u, &event,
              &state_error) == COPPER_DESIGN_STATE_OK &&
              strcmp(event.action, "engineering.run.captured") == 0,
              "engineering event is persisted");
    }

    copper_design_state_close(&state);
    arena_destroy(&arena);
    (void)fs_remove_tree(base);
    if (failures != 0) {
        fprintf(stderr, "%d integration test(s) failed.\n", failures);
        return 1;
    }
    puts("Design-state engineering integration tests passed.");
    return 0;
}
