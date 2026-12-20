#ifdef NDEBUG
#undef NDEBUG
#endif

#include "design_state_integration.h"
#include "filesystem.h"
#include "schematic.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CopperDesignPipelineModelTemplate source_model(void) {
  CopperDesignPipelineModelTemplate model;
  memset(&model, 0, sizeof(model));
  model.model_id = "dc_source_ideal";
  model.element.kind = CIRCUIT_VOLTAGE_SOURCE;
  model.element.value_si = 5.0;
  model.pin_numbers[0] = "1";
  model.pin_numbers[1] = "2";
  model.pin_count = 2u;
  model.use_intent_value = true;
  return model;
}

static bool adapter_has_issue(const CopperR3KicadAdapterResult *result,
                              const char *code) {
  if (result == NULL || code == NULL)
    return false;
  for (size_t i = 0u; i < result->issue_count; ++i)
    if (result->issues[i].code != NULL &&
        strcmp(result->issues[i].code, code) == 0)
      return true;
  return false;
}

static void join_source_path(char *out, size_t capacity, const char *relative) {
  char path[FS_PATH_MAX];
  assert(fs_path_join(path, sizeof(path), COPPER_TEST_SOURCE_DIR, relative) ==
         FS_OK);
  assert(fs_path_absolute(out, capacity, path) == FS_OK);
}

static void test_r3_voltage_divider_compiles_to_native_kicad(void) {
  Arena arena;
  PartCatalogue catalogue;
  PartCatalogueError catalogue_error;
  DesignCatalogueView catalogue_view;
  KicadAssetRootOptions root_options;
  KicadAssetRoots asset_roots;
  CopperDesignPipelineOptions pipeline_options;
  CopperDesignPipelineModelTemplate model;
  CopperR3Intent r3_intent;
  CopperR3Error r3_error;
  CopperR3PipelineResult pipeline_result;
  CopperR3KicadAdapterOptions adapter_options;
  CopperR3KicadAdapterResult adapter_result;
  CopperProject state_project;
  CopperProjectCreateOptions state_project_options;
  CopperProjectError state_project_error;

  CopperDesignState design_state = {0};
  CopperDesignStateError state_error = {0};

  uint64_t candidate_revision = 0u;

  char catalogue_path[FS_PATH_MAX];
  char source_path[FS_PATH_MAX];
  char symbol_root[FS_PATH_MAX];
  char footprint_root[FS_PATH_MAX];
  char output_parent[FS_PATH_MAX];

  const unsigned char *source_json = NULL;
  size_t source_json_length = 0u;

  arena_init(&arena, 2u * 1024u * 1024u);
  join_source_path(catalogue_path, sizeof(catalogue_path),
                   "tests/fixtures/design_pipeline/three_channel_parts.sx");
  join_source_path(source_path, sizeof(source_path),
                   "tests/fixtures/r3/three_channel_without_project_identity.r3.json");
  join_source_path(symbol_root, sizeof(symbol_root),
                   "tests/fixtures/catalogue_resolution/kicad/symbols");
  join_source_path(footprint_root, sizeof(footprint_root),
                   "tests/fixtures/catalogue_resolution/kicad/footprints");
  assert(fs_path_join(output_parent, sizeof(output_parent),
                      COPPER_TEST_BINARY_DIR,
                      "r3_kicad_adapter_output") == FS_OK);
  (void)fs_remove_tree(output_parent);
  assert(fs_create_directories(output_parent) == FS_OK);

  memset(&state_project_options, 0, sizeof(state_project_options));
  state_project_options.parent_directory = output_parent;
  state_project_options.project_name = "R3R4State";
  state_project_options.create_copper_workspace = true;

  assert(copper_project_create(&arena, &state_project_options, &state_project,
                               &state_project_error) == COPPER_PROJECT_OK);

  assert(copper_design_state_open(&design_state, &state_project, true,
                                  &state_error) == COPPER_DESIGN_STATE_OK);

  assert(copper_design_state_create_candidate(
             &design_state, &candidate_revision, &state_error) ==
         COPPER_DESIGN_STATE_OK);

  assert(fs_read_file_arena(&arena, source_path, &source_json,
                            &source_json_length) == FS_OK);
  assert(source_json != NULL && source_json_length > 0u);
  assert(copper_r3_parse(&arena, (const char *)source_json, source_json_length,
                         &r3_intent, &r3_error) == COPPER_R3_OK);
  assert(r3_intent.has_design);
  assert(r3_intent.design.design_id == NULL);
  assert(r3_intent.design.name == NULL);
  assert(copper_r3_readiness(&r3_intent) == COPPER_R3_READY);

  assert(part_catalogue_parse_file(&arena, catalogue_path, &catalogue,
                                   &catalogue_error) == PART_CATALOGUE_OK);
  memset(&catalogue_view, 0, sizeof(catalogue_view));
  catalogue_view.catalogue = &catalogue;
  catalogue_view.source = DESIGN_CATALOGUE_USER;
  catalogue_view.name = "r3-adapter-test";
  catalogue_view.priority = 200;

  memset(&root_options, 0, sizeof(root_options));
  root_options.symbol_root = symbol_root;
  root_options.footprint_root = footprint_root;
  assert(kicad_asset_roots_discover(&arena, &root_options, &asset_roots) ==
         KICAD_DISCOVERY_OK);

  model = source_model();
  memset(&pipeline_options, 0, sizeof(pipeline_options));
  pipeline_options.catalogues = &catalogue_view;
  pipeline_options.catalogue_count = 1u;
  pipeline_options.asset_roots = &asset_roots;
  pipeline_options.check_kicad_assets = true;
  pipeline_options.require_symbol = true;
  pipeline_options.require_footprint = true;
  pipeline_options.require_verified_identity = false;
  pipeline_options.verify_netlist = true;
  pipeline_options.model_templates = &model;
  pipeline_options.model_template_count = 1u;
  pipeline_options.intent_source_path = source_path;
  pipeline_options.design_state = &design_state;

  assert(copper_r3_pipeline_run(&arena, &r3_intent, &pipeline_options,
                                &pipeline_result) == COPPER_R3_OK);
  assert(pipeline_result.readiness == COPPER_R3_READY);
  assert(pipeline_result.pipeline_executed && pipeline_result.design_adapted);
  assert(pipeline_result.pipeline_status == COPPER_DESIGN_PIPELINE_OK);
  assert(pipeline_result.pipeline.status == COPPER_DESIGN_PIPELINE_OK);
  assert(pipeline_result.pipeline.resolution.all_assets_checked);
  assert(pipeline_result.pipeline.resolution.all_assets_resolved);
  assert(pipeline_result.pipeline.topology_complete);
  assert(pipeline_result.pipeline.bindings_complete);
  assert(pipeline_result.pipeline.engineering.simulation_converged);
  /* J1 must retain its physical catalogue identity while the explicit
   * ideal-source model remains available to MNA. */
  {
    bool found_j1 = false;
    for (size_t i = 0u;
         i < pipeline_result.pipeline.engineering.resolved_component_count;
         ++i) {
      const EngineeringResolvedComponent *resolved =
          &pipeline_result.pipeline.engineering.resolved_components[i];
      if (resolved->reference && strcmp(resolved->reference, "J1") == 0) {
        assert(resolved->has_catalogue_part);
        assert(resolved->has_explicit_model);
        assert(resolved->part_record != NULL);
        assert(resolved->symbol_id != NULL && resolved->symbol_id[0] != '\0');
        assert(resolved->footprint_id != NULL &&
               resolved->footprint_id[0] != '\0');
        assert(resolved->circuit_kind == CIRCUIT_VOLTAGE_SOURCE);
        found_j1 = true;
      }
    }
    assert(found_j1);
  }
  assert(pipeline_result.requirement_count == 1u);
  assert(pipeline_result.requirements[0].verdict == COPPER_R3_VERDICT_PASS);
  assert(pipeline_result.fail_count == 0u);

  memset(&adapter_options, 0, sizeof(adapter_options));
  adapter_options.output_parent = output_parent;
  adapter_options.symbol_root = symbol_root;
  adapter_options.footprint_root = footprint_root;
  adapter_options.board_width_nm = INT64_C(180000000);
  adapter_options.board_height_nm = INT64_C(100000000);
  adapter_options.source_r3_json = (const char *)source_json;
  adapter_options.source_r3_json_length = source_json_length;

  CopperR3KicadAdapterStatus adapter_status = copper_r3_kicad_adapter_compile(
      &arena, &r3_intent, &pipeline_result, &adapter_options, &adapter_result);
  if (adapter_status != COPPER_R3_KICAD_ADAPTER_PARTIAL &&
      adapter_status != COPPER_R3_KICAD_ADAPTER_OK) {
    fprintf(stderr, "R3 adapter failed: %s: %s (compiler=%s)\n",
            copper_r3_kicad_adapter_status_name(adapter_status),
            adapter_result.message ? adapter_result.message : "-",
            copper_kicad_compile_status_name(adapter_result.compiler_status));
  }
  assert(adapter_status == COPPER_R3_KICAD_ADAPTER_PARTIAL);
  assert(adapter_result.compiler_invoked);
  assert(adapter_result.compiler_status == COPPER_KICAD_COMPILE_OK);
  assert(adapter_has_issue(&adapter_result, "INITIAL_BOARD_UNROUTED"));
  assert(adapter_has_issue(&adapter_result, "INITIAL_PLACEMENT_NOT_LEGALIZED"));
  assert(adapter_result.component_count == 13u);
  assert(adapter_result.pin_count == 26u);
  assert(adapter_result.net_count == 5u);
  assert(adapter_result.no_connect_count == 0u);
  assert(!adapter_result.compiler.routing_generated);
  assert(adapter_result.source_r3_sha256 != NULL);
  assert(strstr(adapter_result.compiler.project_directory, "Copper_") != NULL);
  assert(fs_file_exists(adapter_result.compiler.schematic_path));
  assert(fs_file_exists(adapter_result.compiler.board_path));
  assert(fs_file_exists(adapter_result.compiler.project_file_path));
  assert(fs_file_exists(adapter_result.compiler.manifest_path));

  /* R4.1: physical identity is emitted independently from the simulation
   * model, including on J1 which is both a connector and ideal source. */
  void *native_text = NULL;
  size_t native_text_length = 0u;
  assert(fs_read_file(adapter_result.compiler.schematic_path, &native_text,
                      &native_text_length) == FS_OK);
  assert(strstr((const char *)native_text, "Copper Part ID") != NULL);
  assert(strstr((const char *)native_text, "Copper Simulation Model") != NULL);
  assert(strstr((const char *)native_text, "C4182392") != NULL);
  assert(strstr((const char *)native_text, "C471806") != NULL);
  assert(strstr((const char *)native_text, "pipeline_input_connector") != NULL);
  assert(strstr((const char *)native_text, "Copper Identity Source URL") != NULL);
  assert(strstr((const char *)native_text, "dc_source_ideal") != NULL);
  assert(strstr((const char *)native_text, "Connector_Generic:Conn_01x02") != NULL);
  assert(strstr((const char *)native_text,
                "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical") != NULL);
  assert(strstr((const char *)native_text, "Copper Identity Status") != NULL);
  assert(strstr((const char *)native_text, "Copper Identity Source URL") != NULL);
  assert(strstr((const char *)native_text, "Copper Identity Source Document") != NULL);
  assert(strstr((const char *)native_text, "Copper Identity Verified By") != NULL);
  assert(strstr((const char *)native_text, "UNVERIFIED") != NULL);
  free(native_text);

  native_text = NULL;
  native_text_length = 0u;
  assert(fs_read_file(adapter_result.compiler.board_path, &native_text,
                      &native_text_length) == FS_OK);
  assert(strstr((const char *)native_text, "Copper Part ID") != NULL);
  assert(strstr((const char *)native_text, "LCSC") != NULL);
  assert(strstr((const char *)native_text, "C4182392") != NULL);
  assert(strstr((const char *)native_text, "C471806") != NULL);
  assert(strstr((const char *)native_text, "pipeline_input_connector") != NULL);
  assert(strstr((const char *)native_text, "dc_source_ideal") != NULL);
  free(native_text);

  /* R4.1/R4.2: native project settings carry Power/Signal assignments and
   * direct DFM-to-KiCad rule mappings. The compiler independently parses the
   * generated .kicad_pro and validates each assignment/value before PASS. */
  native_text = NULL;
  native_text_length = 0u;
  assert(fs_read_file(adapter_result.compiler.project_file_path, &native_text,
                      &native_text_length) == FS_OK);
  assert(strstr((const char *)native_text, "netclass_assignments") != NULL);
  assert(strstr((const char *)native_text, "\"version\": 5") != NULL);
  assert(strstr((const char *)native_text, "tuning_profile") != NULL);
  assert(strstr((const char *)native_text, "Power") != NULL);
  assert(strstr((const char *)native_text, "Signal") != NULL);
  assert(strstr((const char *)native_text, "\"VIN\"") != NULL);
  assert(strstr((const char *)native_text, "min_clearance") != NULL);
  assert(strstr((const char *)native_text, "min_track_width") != NULL);
  assert(strstr((const char *)native_text, "min_via_diameter") != NULL);
  assert(strstr((const char *)native_text, "min_via_annular_width") != NULL);
  assert(strstr((const char *)native_text, "min_copper_edge_clearance") != NULL);
  assert(strstr((const char *)native_text, "min_silk_clearance") != NULL);
  assert(strstr((const char *)native_text, "min_text_height") != NULL);
  assert(strstr((const char *)native_text, "min_silk_line_width") != NULL);
  free(native_text);

  native_text = NULL;
  native_text_length = 0u;
  assert(fs_read_file(adapter_result.adapter_report_path, &native_text,
                      &native_text_length) == FS_OK);
  assert(strstr((const char *)native_text, "\"net_class_count\": 2") != NULL);
  assert(strstr((const char *)native_text, "\"net_assignment_count\": 5") != NULL);
  assert(strstr((const char *)native_text, "\"board_rule_count\": 8") != NULL);
  assert(strstr((const char *)native_text, "\"netclass_dimensions_provisional\": false") != NULL);
  assert(strstr((const char *)native_text, "NET_CLASS_NOT_PROPAGATED") == NULL);
  assert(strstr((const char *)native_text, "FABRICATION_RULES_NOT_EMITTED") == NULL);
  assert(strstr((const char *)native_text, "NATIVE_RULES_SETTINGS_ONLY") != NULL);
  free(native_text);
  assert(fs_file_exists(adapter_result.source_r3_path));
  assert(fs_file_exists(adapter_result.adapter_report_path));

  CopperDesignStateR3KicadRun state_run = {.pipeline = &pipeline_result,
                                           .adapter = &adapter_result};

  assert(copper_design_state_capture_r3_kicad_run(&design_state, &state_run,
                                                  &state_error) ==
         COPPER_DESIGN_STATE_OK);

  CopperArtifactView artifact;

  assert(copper_design_state_get_artifact(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE, "r4.schematic",
             &artifact, &state_error) == COPPER_DESIGN_STATE_OK);

  assert(artifact.file_state == COPPER_ARTIFACT_FILE_PRESENT);
  assert(artifact.status == COPPER_ARTIFACT_PASS);

  assert(copper_design_state_get_artifact(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE, "r4.pcb", &artifact,
             &state_error) == COPPER_DESIGN_STATE_OK);

  assert(artifact.file_state == COPPER_ARTIFACT_FILE_PRESENT);

  void *preserved = NULL;
  size_t preserved_length = 0u;
  assert(fs_read_file(adapter_result.source_r3_path, &preserved,
                      &preserved_length) == FS_OK);
  assert(preserved_length == source_json_length);
  assert(memcmp(preserved, source_json, source_json_length) == 0);
  free(preserved);

  Arena readback_arena;
  arena_init(&readback_arena, 1024u * 1024u);
  SchematicIR schematic;
  SchematicDiag schematic_diag;
  Board board;
  BoardDiag board_diag;
  assert(schematic_load_kicad(adapter_result.compiler.schematic_path,
                              &readback_arena, &schematic,
                              &schematic_diag) == SCHEMATIC_OK);
  assert(board_load_kicad(adapter_result.compiler.board_path, &readback_arena,
                          &board, &board_diag) == BOARD_OK);
  assert(schematic.symbol_count == 13u);
  assert(schematic.label_count == 26u);
  assert(board.footprint_count == 13u);
  assert(board.pad_count == 26u);
  assert(board.net_count == 6u); /* Five design nets plus KiCad's net 0. */
  {
    bool r1_lcsc = false, r2_lcsc = false;
    for (size_t fi = 0u; fi < board.footprint_count; ++fi) {
      const BoardFootprint *fp = &board.footprints[fi];
      if (fp->reference && strcmp(fp->reference, "R1") == 0)
        r1_lcsc = fp->lcsc_id && strcmp(fp->lcsc_id, "C4182392") == 0;
      if (fp->reference && strcmp(fp->reference, "R2") == 0)
        r2_lcsc = fp->lcsc_id && strcmp(fp->lcsc_id, "C471806") == 0;
    }
    assert(r1_lcsc && r2_lcsc);
  }
  assert(board.track_count == 0u && board.via_count == 0u);
  arena_destroy(&readback_arena);

  /* The pipeline model must still represent the same R3 design. A stale or
   * caller-tampered pipeline result must not be compiled under this source's
   * provenance hash. */
  CopperR3PipelineResult tampered_pipeline = pipeline_result;
  CopperDesignIntent tampered_design = pipeline_result.pipeline.parsed_intent;
  CopperIntentComponent tampered_components[13];
  assert(tampered_design.component_count == 13u);
  memcpy(tampered_components, tampered_design.components,
         sizeof(tampered_components));
  tampered_components[0].value = "tampered-value";
  tampered_design.components = tampered_components;
  tampered_pipeline.pipeline.intent = &tampered_design;
  CopperR3KicadAdapterResult tampered_result;
  assert(copper_r3_kicad_adapter_compile(&arena, &r3_intent, &tampered_pipeline,
                                         &adapter_options, &tampered_result) ==
         COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE);
  assert(!tampered_result.compiler_invoked);
  assert(tampered_result.compiler.project_directory == NULL);

  /* The exact raw source JSON is part of the provenance contract. */
  char *mismatched_source = (char *)malloc(source_json_length + 1u);
  assert(mismatched_source != NULL);
  memcpy(mismatched_source, source_json, source_json_length);
  mismatched_source[source_json_length] = '\0';
  char *language = strstr(mismatched_source, "\"source_language\": \"en\"");
  assert(language != NULL);
  language[strlen("\"source_language\": \"")] = 'f';
  CopperR3KicadAdapterOptions mismatched_options = adapter_options;
  mismatched_options.source_r3_json = mismatched_source;
  CopperR3KicadAdapterResult mismatched_result;
  assert(copper_r3_kicad_adapter_compile(
             &arena, &r3_intent, &pipeline_result, &mismatched_options,
             &mismatched_result) == COPPER_R3_KICAD_ADAPTER_ERR_ARGUMENT);
  assert(!mismatched_result.compiler_invoked);
  free(mismatched_source);

  CopperPipelineStageView stage;

  assert(copper_design_state_get_pipeline_stage(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE,
             COPPER_STAGE_SCHEMATIC_GENERATION, &stage,
             &state_error) == COPPER_DESIGN_STATE_OK);

  assert(stage.status == COPPER_PIPELINE_PASS);

  assert(copper_design_state_get_pipeline_stage(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE,
             COPPER_STAGE_PCB_GENERATION, &stage,
             &state_error) == COPPER_DESIGN_STATE_OK);

  assert(stage.status == COPPER_PIPELINE_PASS);

  assert(copper_design_state_get_pipeline_stage(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE,
             COPPER_STAGE_NETLIST_PARITY, &stage,
             &state_error) == COPPER_DESIGN_STATE_OK);

  assert(stage.status == COPPER_PIPELINE_UNVERIFIED);

  assert(copper_design_state_get_pipeline_stage(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE,
             COPPER_STAGE_DFM_ROUTING, &stage,
             &state_error) == COPPER_DESIGN_STATE_OK);

  assert(stage.status == COPPER_PIPELINE_SKIPPED);

  CopperEvidenceView evidence;

  assert(copper_design_state_get_evidence(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE,
             "r4.internal_readback", &evidence,
             &state_error) == COPPER_DESIGN_STATE_OK);

  assert(evidence.verdict == COPPER_EVIDENCE_VERDICT_PASS);

  assert(copper_design_state_get_evidence(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE,
             "r4.kicad_oracle_pending", &evidence,
             &state_error) == COPPER_DESIGN_STATE_OK);

  assert(evidence.verdict == COPPER_EVIDENCE_VERDICT_UNVERIFIED);

  CopperDesignStateSummary summary;

  assert(copper_design_state_get_summary(
             &design_state, COPPER_DESIGN_STATE_CANDIDATE, &summary,
             &state_error) == COPPER_DESIGN_STATE_OK);

  assert(!summary.ready_for_manufacturing);

  /* Four-layer requests must be rejected before creating a compiler output. */
  CopperR3PipelineResult unsupported = pipeline_result;
  CopperDesignIntent unsupported_design =
      pipeline_result.pipeline.parsed_intent;
  unsupported_design.dfm.layer_count = 4u;
  unsupported.pipeline.intent = &unsupported_design;
  CopperR3KicadAdapterResult rejected;
  assert(copper_r3_kicad_adapter_compile(&arena, &r3_intent, &unsupported,
                                         &adapter_options, &rejected) ==
         COPPER_R3_KICAD_ADAPTER_ERR_UNSUPPORTED);
  assert(rejected.compiler.project_directory == NULL);

  copper_design_state_close(&design_state);

  arena_destroy(&arena);
  (void)fs_remove_tree(output_parent);
}

int main(void) {
  test_r3_voltage_divider_compiles_to_native_kicad();
  puts("Copper R3-to-R4 KiCad adapter tests: PASS");
  return 0;
}
