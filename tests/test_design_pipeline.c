#ifdef NDEBUG
#undef NDEBUG
#endif
#include "design_pipeline.h"
#include "copper_r3.h"
#include "filesystem.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool read_file(const char *path, char *buffer, size_t capacity, size_t *length) {
    void *data = NULL;
    size_t count = 0u;
    if (buffer == NULL || capacity == 0u || fs_read_file(path, &data, &count) != FS_OK)
        return false;
    if (data == NULL || count >= capacity) {
        free(data);
        return false;
    }
    memcpy(buffer, data, count);
    free(data);
    buffer[count] = '\0';
    if (length != NULL) *length = count;
    return true;
}

static void load_pipeline_inputs(Arena *catalogue_arena, PartCatalogue *catalogue,
                                 DesignCatalogueView *view,
                                 char *json, size_t json_capacity,
                                 size_t *json_length) {
    char catalogue_path[4096];
    char intent_path[4096];
    PartCatalogueError error;
    (void)snprintf(catalogue_path, sizeof(catalogue_path),
        "%s/tests/fixtures/design_pipeline/parts.sx", COPPER_TEST_SOURCE_DIR);
    (void)snprintf(intent_path, sizeof(intent_path),
        "%s/examples/voltage_divider_mna.intent.json", COPPER_TEST_SOURCE_DIR);
    assert(part_catalogue_parse_file(catalogue_arena, catalogue_path,
                                     catalogue, &error) == PART_CATALOGUE_OK);
    view->catalogue = catalogue;
    view->source = DESIGN_CATALOGUE_USER;
    view->name = "design-pipeline-test";
    view->priority = 200;
    assert(read_file(intent_path, json, json_capacity, json_length));
}

static CopperDesignPipelineModelTemplate divider_source_model(void) {
    CopperDesignPipelineModelTemplate model;
    memset(&model, 0, sizeof(model));
    model.model_id = "dc_source_ideal";
    model.element.kind = CIRCUIT_VOLTAGE_SOURCE;
    model.element.value_si = 5.0;
    model.pin_numbers[0] = "1"; /* positive source terminal */
    model.pin_numbers[1] = "2"; /* negative/source return */
    model.pin_count = 2u;
    model.use_intent_value = true;
    return model;
}

static void test_voltage_divider_from_intent_json(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);
    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;

    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    if (status != COPPER_DESIGN_PIPELINE_OK) {
        size_t report_length = 0u;
        char *report = copper_design_pipeline_report_to_text(
            &run_arena, &result, &report_length);
        if (report != NULL) fprintf(stderr, "%s\n", report);
        for (size_t i = 0; i < result.issue_count; ++i)
            fprintf(stderr, "pipeline issue %s: %s\n",
                result.issues[i].code, result.issues[i].message);
    }
    assert(status == COPPER_DESIGN_PIPELINE_OK);
    assert(result.intent_parsed);
    assert(result.resolution_complete);
    assert(result.topology_available && result.topology_complete);
    assert(result.bindings_complete && result.binding_count == 3u);
    assert(result.engineering.circuit_built);
    assert(result.engineering.simulation_converged);
    assert(result.electrical_ready);
    assert(result.requirement_count == 1u);
    assert(result.requirements_evaluated && result.requirements_passed);
    assert(result.requirements[0].evaluated && result.requirements[0].passed);
    assert(fabs(result.requirements[0].actual_si - 3.0) < 1.0e-8);
    assert(result.engineering.circuit.element_count == 3u);
    assert(result.engineering.operating_point.element_current_count == 3u);

    size_t vout_index = SIZE_MAX;
    for (size_t i = 0; i < result.intent->net_count; ++i)
        if (strcmp(result.intent->nets[i].name, "VOUT") == 0) vout_index = i;
    assert(vout_index != SIZE_MAX);
    uint32_t vout_node = result.engineering.net_nodes[vout_index];
    assert(vout_node < result.engineering.operating_point.node_voltage_count);
    assert(fabs(result.engineering.operating_point.node_voltages_v[vout_node] - 3.0) < 1.0e-8);

    size_t report_length = 0u;
    char *report = copper_design_pipeline_report_to_text(&run_arena, &result, &report_length);
    assert(report != NULL && report_length > 0u);
    assert(strstr(report, "SCOPE: PRE-LAYOUT ELECTRICAL ANALYSIS ONLY") != NULL);
    assert(strstr(report, "MNA SOLVER") != NULL);
    assert(strstr(report, "VOUT") != NULL);
    assert(strstr(report, "3.000000") != NULL || strstr(report, "3.0") != NULL);

    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}

static void test_R2_06_and_R2_09_verifiers_are_wired_into_pipeline(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);

    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;
    options.verify_netlist = true;

    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);

    /* The fixture intentionally skips KiCad asset extraction, so electrical
       pin types are unknown. The pipeline must report UNVERIFIED, still run
       MNA for diagnostics, and return PARTIAL rather than claiming readiness. */
    assert(status == COPPER_DESIGN_PIPELINE_PARTIAL);
    assert(result.netlist_verification_available);
    assert(result.netlist_verification.status ==
           COPPER_NETLIST_VERIFY_UNVERIFIED);
    assert(result.companion_verification_available);
    assert(result.companion_verification.status ==
           PART_COMPANION_VERIFY_UNVERIFIED);
    assert(result.engineering.circuit_built);
    assert(result.engineering.simulation_converged);
    assert(result.engineering.electrical_ready);
    assert(!result.electrical_ready);
    assert(result.requirements_evaluated && result.requirements_passed);

    size_t report_length = 0u;
    char *report = copper_design_pipeline_report_to_text(
        &run_arena, &result, &report_length);
    assert(report != NULL && report_length > 0u);
    assert(strstr(report, "NETLIST VERIFICATION") != NULL);
    assert(strstr(report, "COMPANION REQUIREMENTS") != NULL);

    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}

static void test_requested_value_cannot_contradict_selected_part(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);
    /* Change the requested R1 value from 1k to 10k while retaining the 1k
     * canonical part ID. A deterministic engine must reject this mismatch. */
    char *value = strstr(json, "\"value\": \"1k\"");
    assert(value != NULL);
    memcpy(value + strlen("\"value\": \""), "2k", 2u);
    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;
    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    assert(status == COPPER_DESIGN_PIPELINE_REJECTED);
    bool found_mismatch = false;
    for (size_t i = 0; i < result.issue_count; ++i)
        if (strcmp(result.issues[i].code, "VALUE_CATALOGUE_MISMATCH") == 0)
            found_mismatch = true;
    assert(found_mismatch);
    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}

static void test_connector_without_model_is_physical_only(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);
    options.catalogues = &view;
    options.catalogue_count = 1u;
    /* J1 has no source model in this test: it remains physical-only.
     * The absent source may prevent the electrical requirement from passing,
     * but it must not be rejected as an unsupported connector model. */
    (void)copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    assert(result.bindings_complete);
    assert(result.binding_count == 3u);
    assert(result.bindings[2].reference != NULL);
    assert(strcmp(result.bindings[2].reference, "J1") == 0);
    assert(result.bindings[2].physical_only);
    assert(result.bindings[2].part != NULL);
    assert(result.bindings[2].part->kind == PART_KIND_CONNECTOR);
    for (size_t i = 0; i < result.issue_count; ++i)
        assert(strcmp(result.issues[i].code, "MODEL_TEMPLATE_REQUIRED") != 0);
    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}



static void test_small_capacitor_value_mismatch_uses_relative_tolerance(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    PartCatalogueError catalogue_error;
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    const char *json =
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
        "\"design_id\":\"small-cap-mismatch\",\"name\":\"Small capacitor mismatch\","
        "\"components\":[{\"reference\":\"C1\",\"kind\":\"capacitor\","
        "\"value\":\"2nF\",\"part_id\":\"pipeline_capacitor_1nf\"}],"
        "\"nets\":[{\"name\":\"N1\"},{\"name\":\"GND\"}],"
        "\"connections\":[{\"reference\":\"C1\",\"pin\":\"1\",\"net\":\"N1\"},"
        "{\"reference\":\"C1\",\"pin\":\"2\",\"net\":\"GND\"}]}";
    char catalogue_path[4096];
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 8192u);
    arena_init(&run_arena, 16384u);
    (void)snprintf(catalogue_path, sizeof(catalogue_path),
        "%s/tests/fixtures/design_pipeline/small_parts.sx", COPPER_TEST_SOURCE_DIR);
    assert(part_catalogue_parse_file(&catalogue_arena, catalogue_path,
        &catalogue, &catalogue_error) == PART_CATALOGUE_OK);
    view.catalogue = &catalogue;
    view.source = DESIGN_CATALOGUE_USER;
    view.name = "small-component-test";
    view.priority = 200;
    options.catalogues = &view;
    options.catalogue_count = 1u;
    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, strlen(json), &options, &result);
    assert(status == COPPER_DESIGN_PIPELINE_REJECTED);
    bool mismatch = false;
    for (size_t i = 0; i < result.issue_count; ++i)
        if (strcmp(result.issues[i].code, "VALUE_CATALOGUE_MISMATCH") == 0)
            mismatch = true;
    assert(mismatch);
    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}

static void test_explicit_model_pin_mapping_must_match_symbol_inventory(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);
    source_model.pin_numbers[1] = "3";
    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;
    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    assert(status == COPPER_DESIGN_PIPELINE_REJECTED);
    bool unknown_pin = false;
    for (size_t i = 0; i < result.issue_count; ++i)
        if (strcmp(result.issues[i].code, "MODEL_TEMPLATE_PIN_UNKNOWN") == 0)
            unknown_pin = true;
    assert(unknown_pin);
    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}

static void test_explicit_model_pin_mapping_rejects_duplicate_pins(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);
    source_model.pin_numbers[1] = "1";
    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;
    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    assert(status == COPPER_DESIGN_PIPELINE_REJECTED);
    bool duplicate_pin = false;
    for (size_t i = 0; i < result.issue_count; ++i)
        if (strcmp(result.issues[i].code, "MODEL_TEMPLATE_PIN_DUPLICATE") == 0)
            duplicate_pin = true;
    assert(duplicate_pin);
    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}

static void test_pipeline_records_candidate_state(void) {
    Arena catalogue_arena, project_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    CopperProject project;
    CopperProjectCreateOptions project_options;
    CopperProjectError project_error;
    CopperDesignState state = {0};
    CopperDesignStateError state_error;
    uint64_t candidate_revision = 0u;
    char cwd[FS_PATH_MAX];
    char base[FS_PATH_MAX];

    memset(&options, 0, sizeof(options));
    memset(&project_options, 0, sizeof(project_options));
    memset(&state_error, 0, sizeof(state_error));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&project_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);
    assert(fs_get_current_directory(cwd, sizeof(cwd)) == FS_OK);
    int written = snprintf(base, sizeof(base), "%s/design_pipeline_state_%lld",
                           cwd, (long long)time(NULL));
    assert(written > 0 && (size_t)written < sizeof(base));
    assert(fs_create_directories(base) == FS_OK);
    project_options.parent_directory = base;
    project_options.project_name = "DividerState";
    project_options.create_copper_workspace = true;
    assert(copper_project_create(&project_arena, &project_options,
        &project, &project_error) == COPPER_PROJECT_OK);
    assert(copper_design_state_open(&state, &project, true, &state_error) ==
        COPPER_DESIGN_STATE_OK);
    assert(copper_design_state_create_candidate(&state, &candidate_revision,
        &state_error) == COPPER_DESIGN_STATE_OK);
    assert(candidate_revision != 0u);

    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;
    options.design_state = &state;
    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    assert(status == COPPER_DESIGN_PIPELINE_OK);

    CopperArtifactView artifact;
    assert(copper_design_state_get_artifact(&state, COPPER_DESIGN_STATE_CANDIDATE,
        "pipeline.mna", &artifact, &state_error) == COPPER_DESIGN_STATE_OK);
    assert(artifact.type == COPPER_ARTIFACT_MNA_RESULT);
    assert(artifact.status == COPPER_ARTIFACT_PASS);

    CopperPipelineStageView stage;
    assert(copper_design_state_get_pipeline_stage(&state, COPPER_DESIGN_STATE_CANDIDATE,
        COPPER_STAGE_MNA_BASELINE, &stage, &state_error) == COPPER_DESIGN_STATE_OK);
    assert(stage.status == COPPER_PIPELINE_PASS);

    CopperEvidenceView evidence;
    assert(copper_design_state_get_evidence(&state, COPPER_DESIGN_STATE_CANDIDATE,
        "intent.requirement.000", &evidence, &state_error) == COPPER_DESIGN_STATE_OK);
    assert(evidence.verdict == COPPER_EVIDENCE_VERDICT_PASS);
    assert(evidence.has_actual && fabs(evidence.actual - 3.0) < 1.0e-8);

    copper_design_state_close(&state);
    arena_destroy(&run_arena);
    arena_destroy(&project_arena);
    arena_destroy(&catalogue_arena);
}


static void test_catalogue_model_id_fallback_and_template_pin_ownership(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    char positive_pin[] = "1";
    char negative_pin[] = "2";
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);

    /* The catalogue's resolved PartRecord.model_id should select the source
     * template when the prompt does not redundantly repeat model_id. */
    const char *field = ",\n      \"model_id\": \"dc_source_ideal\"";
    char *model_id_field = strstr(json, field);
    assert(model_id_field != NULL);
    size_t field_length = strlen(field);
    memmove(model_id_field, model_id_field + field_length,
            json_length - (size_t)(model_id_field - json) - field_length + 1u);
    json_length -= field_length;

    source_model.reference = NULL;
    source_model.pin_numbers[0] = positive_pin;
    source_model.pin_numbers[1] = negative_pin;
    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;

    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    if (status != COPPER_DESIGN_PIPELINE_OK) {
        fprintf(stderr, "catalogue model fallback status=%s\n",
                copper_design_pipeline_status_name(status));
        for (size_t i = 0; i < result.issue_count; ++i)
            fprintf(stderr, "  %s: %s\n", result.issues[i].code,
                    result.issues[i].message);
    }
    assert(status == COPPER_DESIGN_PIPELINE_OK);
    assert(fabs(result.requirements[0].actual_si - 3.0) < 1.0e-8);

    /* The returned bindings belong to the run arena and do not borrow caller
     * stack buffers from the model-template registry. */
    positive_pin[0] = 'x';
    negative_pin[0] = 'y';
    assert(strcmp(result.bindings[2].pin_numbers[0], "1") == 0);
    assert(strcmp(result.bindings[2].pin_numbers[1], "2") == 0);
    assert(result.bindings[2].element_template.reference != NULL);
    assert(strcmp(result.bindings[2].element_template.reference, "J1") == 0);

    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}


static void test_R2_06_pipeline_carries_catalogue_pin_specs(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    PartPinElectricalSpec specs[2];
    PartRecord *resistor = NULL;

    memset(&options, 0, sizeof(options));
    memset(specs, 0, sizeof(specs));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);

    for (size_t i = 0; i < catalogue.part_count; ++i) {
        if (catalogue.parts[i].id &&
            strcmp(catalogue.parts[i].id, "pipeline_resistor_1k") == 0) {
            resistor = &catalogue.parts[i];
            break;
        }
    }
    assert(resistor != NULL && resistor->pin_count == 2u);
    for (size_t i = 0; i < 2u; ++i) {
        specs[i].symbol_unit = 0u;
        specs[i].body_style = 1u;
        specs[i].symbol_pin = resistor->pins[i].symbol_pin;
        specs[i].role = PART_PIN_ROLE_PASSIVE;
        specs[i].source.url = "https://example.invalid/resistor-datasheet.pdf";
        specs[i].source.document = "Resistor Datasheet";
        specs[i].source.status = PART_SOURCE_UNVERIFIED;
    }
    resistor->pin_specs = specs;
    resistor->pin_spec_count = 2u;

    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;
    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    assert(status == COPPER_DESIGN_PIPELINE_OK);

    const CopperTopologyTerminal *pin1 =
        copper_topology_find_terminal(&result.topology, "R1", "1");
    assert(pin1 != NULL);
    assert(pin1->has_part_electrical_spec);
    assert(pin1->part_electrical_spec.role == PART_PIN_ROLE_PASSIVE);
    assert(pin1->part_electrical_spec.source.status == PART_SOURCE_UNVERIFIED);
    assert(pin1->has_symbol_unit && pin1->symbol_unit == 0u);
    assert(pin1->has_body_style && pin1->body_style == 1u);
    /* With asset checks disabled, KiCad's pin type is unknown; Copper's
       functional role is still retained separately and must not be invented. */
    assert(pin1->electrical_type == NULL);

    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}


static void test_R2_required_netlist_verification_cannot_be_skipped(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char json[16384];
    size_t json_length = 0u;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 16384u);
    arena_init(&run_arena, 32768u);
    load_pipeline_inputs(&catalogue_arena, &catalogue, &view,
                         json, sizeof(json), &json_length);
    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;
    options.require_netlist_verification = true;
    options.verify_netlist = false;
    CopperDesignPipelineStatus status = copper_design_pipeline_run_json(
        &run_arena, json, json_length, &options, &result);
    assert(status == COPPER_DESIGN_PIPELINE_PARTIAL);
    /* Requiring verification must execute it even when verify_netlist is false.
       This fixture intentionally lacks KiCad pin-type evidence, so the correct
       outcome is UNVERIFIED rather than a false PASS. */
    assert(result.netlist_verification_available);
    assert(result.netlist_verification.status ==
           COPPER_NETLIST_VERIFY_UNVERIFIED);
    assert(!result.netlist_verification_passed);
    assert(!result.electrical_ready);
    bool found_not_pass = false;
    for (size_t i = 0u; i < result.issue_count; ++i)
        if (result.issues[i].code &&
            strcmp(result.issues[i].code, "NETLIST_VERIFICATION_NOT_PASS") == 0)
            found_not_pass = true;
    assert(found_not_pass);
    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}


static void test_three_channel_loaded_divider_with_uploaded_catalogue(void) {
    Arena catalogue_arena, run_arena;
    PartCatalogue catalogue;
    DesignCatalogueView view;
    char catalogue_path[4096];
    char intent_path[4096];
    char json[65536];
    size_t json_length = 0u;
    PartCatalogueError catalogue_error;
    CopperDesignPipelineModelTemplate source_model = divider_source_model();
    CopperDesignPipelineOptions options;
    CopperDesignPipelineResult result;
    CopperR3Intent r3;
    CopperR3Error r3_error;
    memset(&options, 0, sizeof(options));
    arena_init(&catalogue_arena, 65536u);
    arena_init(&run_arena, 262144u);

    (void)snprintf(catalogue_path, sizeof(catalogue_path),
        "%s/tests/fixtures/design_pipeline/three_channel_parts.sx",
        COPPER_TEST_SOURCE_DIR);
    (void)snprintf(intent_path, sizeof(intent_path),
        "%s/tests/fixtures/design_pipeline/three_channel_loaded.r3.json",
        COPPER_TEST_SOURCE_DIR);
    assert(part_catalogue_parse_file(&catalogue_arena, catalogue_path,
                                     &catalogue, &catalogue_error) ==
           PART_CATALOGUE_OK);
    view.catalogue = &catalogue;
    view.source = DESIGN_CATALOGUE_USER;
    view.name = "uploaded-three-channel-catalogue";
    view.priority = 200;
    assert(read_file(intent_path, json, sizeof(json), &json_length));

    options.catalogues = &view;
    options.catalogue_count = 1u;
    options.model_templates = &source_model;
    options.model_template_count = 1u;

    CopperR3Status r3_status = copper_r3_parse(
        &run_arena, json, json_length, &r3, &r3_error);
    if (r3_status != COPPER_R3_OK) {
        fprintf(stderr, "three-channel R3 parse failed: status=%s item=%zu field=%s message=%s\n",
                copper_r3_status_name(r3_status), r3_error.item_index,
                r3_error.field ? r3_error.field : "(none)",
                r3_error.message ? r3_error.message : "(none)");
    }
    assert(r3_status == COPPER_R3_OK);
    assert(copper_r3_readiness(&r3) == COPPER_R3_READY);

    /* The fixture mirrors the actual Manus wrapper: J1 has a custom human-
     * readable description but no component model_id. The exact part_id must
     * resolve without treating that description as a strict search filter;
     * the catalogue's model_id must still select the configured source model. */
    bool j1_intent_matches_logged_wrapper = false;
    for (size_t i = 0u; i < r3.design.component_count; ++i) {
        const CopperIntentComponent *component = &r3.design.components[i];
        if (component->reference && strcmp(component->reference, "J1") == 0) {
            j1_intent_matches_logged_wrapper =
                component->part_id &&
                strcmp(component->part_id, "pipeline_input_connector") == 0 &&
                component->model_id == NULL &&
                component->description &&
                strcmp(component->description,
                    "Passive 2-pin external 5V DC input connector; ideal source "
                    "model used for simulation.") == 0;
            break;
        }
    }
    assert(j1_intent_matches_logged_wrapper);

    CopperDesignPipelineStatus status = copper_design_pipeline_run(
        &run_arena, &r3.design, &options, &result);
    if (status != COPPER_DESIGN_PIPELINE_OK &&
        status != COPPER_DESIGN_PIPELINE_PARTIAL) {
        size_t report_length = 0u;
        char *report = copper_design_pipeline_report_to_text(
            &run_arena, &result, &report_length);
        if (report != NULL) fprintf(stderr, "%s\n", report);
        for (size_t i = 0; i < result.issue_count; ++i)
            fprintf(stderr, "three-channel issue %s: %s\n",
                    result.issues[i].code, result.issues[i].message);
    }
    assert(status == COPPER_DESIGN_PIPELINE_OK ||
           status == COPPER_DESIGN_PIPELINE_PARTIAL);
    assert(result.intent != NULL);
    assert(result.intent->component_count == 13u);
    assert(result.intent->net_count == 5u);
    assert(result.intent->connection_count == 26u);
    assert(result.resolution_complete);
    assert(result.topology_available && result.topology_complete);
    assert(result.bindings_complete && result.binding_count == 13u);
    assert(result.engineering.circuit_built);
    assert(result.engineering.simulation_converged);
    assert(result.engineering.circuit.element_count == 10u);
    assert(result.requirement_count == 3u);
    assert(result.requirements_evaluated && result.requirements_passed);

    size_t physical_only_count = 0u;
    bool input_source_modelled = false;
    for (size_t i = 0u; i < result.binding_count; ++i) {
        const EngineeringComponentBinding *binding = &result.bindings[i];
        if (binding->physical_only) {
            ++physical_only_count;
            assert(binding->part != NULL);
            assert(binding->part->kind == PART_KIND_CONNECTOR);
            assert(!binding->has_element_template);
        }
        if (binding->reference && strcmp(binding->reference, "J1") == 0) {
            input_source_modelled = binding->has_element_template &&
                !binding->physical_only &&
                binding->element_template.kind == CIRCUIT_VOLTAGE_SOURCE &&
                binding->element_template.has_dc_value &&
                fabs(binding->element_template.value_si - 5.0) < 1.0e-12;
        }
    }
    assert(physical_only_count == 3u);
    assert(input_source_modelled);

    const char *output_nets[] = {"VOUT_A", "VOUT_B", "VOUT_C"};
    for (size_t ri = 0u; ri < 3u; ++ri) {
        assert(result.requirements[ri].evaluated);
        assert(result.requirements[ri].passed);
        assert(fabs(result.requirements[ri].actual_si -
                    2.142857142857143) < 1.0e-6);
        size_t net_index = SIZE_MAX;
        for (size_t ni = 0u; ni < result.intent->net_count; ++ni)
            if (strcmp(result.intent->nets[ni].name, output_nets[ri]) == 0)
                net_index = ni;
        assert(net_index != SIZE_MAX);
        uint32_t node = result.engineering.net_nodes[net_index];
        assert(node < result.engineering.operating_point.node_voltage_count);
        assert(fabs(result.engineering.operating_point.node_voltages_v[node] -
                    2.142857142857143) < 1.0e-6);
    }

    arena_destroy(&run_arena);
    arena_destroy(&catalogue_arena);
}

int main(void) {
    test_voltage_divider_from_intent_json();
    test_three_channel_loaded_divider_with_uploaded_catalogue();
    test_R2_required_netlist_verification_cannot_be_skipped();
    test_R2_06_and_R2_09_verifiers_are_wired_into_pipeline();
    test_R2_06_pipeline_carries_catalogue_pin_specs();
    test_requested_value_cannot_contradict_selected_part();
    test_connector_without_model_is_physical_only();
    test_small_capacitor_value_mismatch_uses_relative_tolerance();
    test_explicit_model_pin_mapping_must_match_symbol_inventory();
    test_explicit_model_pin_mapping_rejects_duplicate_pins();
    test_catalogue_model_id_fallback_and_template_pin_ownership();
    test_pipeline_records_candidate_state();
    puts("design pipeline tests passed");
    return 0;
}
