#ifdef NDEBUG
#undef NDEBUG
#endif
#include "copper_project.h"
#include "copper_r3_pipeline.h"
#include "cplx.h"
#include "design_state.h"
#include "filesystem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool read_file(const char *path, char *buffer, size_t capacity,
                      size_t *length) {
  void *data = NULL;
  size_t count = 0u;
  if (buffer == NULL || capacity == 0u ||
      fs_read_file(path, &data, &count) != FS_OK)
    return false;
  if (data == NULL || count >= capacity) {
    free(data);
    return false;
  }
  memcpy(buffer, data, count);
  free(data);
  buffer[count] = '\0';
  if (length != NULL)
    *length = count;
  return true;
}

static CopperDesignPipelineModelTemplate source_model(void) {
  CopperDesignPipelineModelTemplate model;
  memset(&model, 0, sizeof(model));

  model.model_id = "dc_source_ideal";
  model.element.kind = CIRCUIT_VOLTAGE_SOURCE;
  model.element.value_si = 5.0;
  model.element.ac_value = cplx(1.0, 0.0);
  model.element.has_dc_value = true;

  model.element.waveform.kind = CIRCUIT_WAVEFORM_SIN;
  model.element.waveform.p[0] = 5.0;    /* offset */
  model.element.waveform.p[1] = 1.0;    /* amplitude */
  model.element.waveform.p[2] = 1000.0; /* frequency, Hz */
  model.element.waveform.p[3] = 0.0;    /* delay */
  model.element.waveform.p[4] = 0.0;    /* damping */
  model.element.waveform.p[5] = 0.0;    /* phase, radians */

  model.pin_numbers[0] = "1";
  model.pin_numbers[1] = "2";
  model.pin_count = 2u;
  model.use_intent_value = true;

  return model;
}

static void test_r3_executes_existing_pipeline_and_evaluates_dc(void) {
  Arena file_arena, run_arena;
  PartCatalogue catalogue;
  DesignCatalogueView catalogue_view;
  CopperDesignPipelineOptions pipeline_options;
  CopperR3Intent r3_intent;
  CopperR3PipelineResult result;
  CopperR3Error error;
  char catalogue_path[4096];
  char design_path[4096];
  char design_json[32768];
  char envelope[65536];
  size_t design_length = 0u;
  int envelope_length;
  PartCatalogueError catalogue_error;
  CopperDesignPipelineModelTemplate model = source_model();

  (void)snprintf(catalogue_path, sizeof(catalogue_path),
                 "%s/tests/fixtures/design_pipeline/parts.sx",
                 COPPER_TEST_SOURCE_DIR);
  (void)snprintf(design_path, sizeof(design_path),
                 "%s/examples/voltage_divider_mna.intent.json",
                 COPPER_TEST_SOURCE_DIR);
  arena_init(&file_arena, 32768u);
  arena_init(&run_arena, 262144u);
  assert(part_catalogue_parse_file(&file_arena, catalogue_path, &catalogue,
                                   &catalogue_error) == PART_CATALOGUE_OK);
  memset(&catalogue_view, 0, sizeof(catalogue_view));
  catalogue_view.catalogue = &catalogue;
  catalogue_view.source = DESIGN_CATALOGUE_USER;
  catalogue_view.name = "r3-pipeline-test";
  catalogue_view.priority = 200;
  assert(
      read_file(design_path, design_json, sizeof(design_json), &design_length));

  envelope_length = snprintf(
      envelope, sizeof(envelope),
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"source_language\":\"en\",\"original_request\":\"Build a 5 V output "
      "from a 5 V source using a resistor divider.\","
      "\"extraction_complete\":true,\"requirements\":["
      "{\"id\":\"vout_band\",\"quantity\":\"voltage\",\"subject_kind\":\"net\","
      "\"subject\":\"VOUT\",\"check\":\"mna_dc\",\"unit\":\"V\",\"minimum\":2."
      "99,\"maximum\":3.01},"
      "{\"id\":\"r1_current\",\"quantity\":\"current\",\"subject_kind\":"
      "\"component\",\"subject\":\"R1\",\"check\":\"mna_dc\",\"unit\":\"mA\","
      "\"minimum\":1.99,\"maximum\":2.01},"
      "{\"id\":\"r1_voltage_rating\",\"quantity\":\"voltage\",\"subject_kind\":"
      "\"component\",\"subject\":\"R1\",\"condition\":\"maximum\",\"check\":"
      "\"catalogue\",\"unit\":\"V\",\"minimum\":60,\"maximum\":100},"
      "{\"id\":\"ac_vout_pass\",\"quantity\":\"voltage\",\"subject_kind\":"
      "\"net\","
      "\"subject\":\"VOUT\",\"check\":\"mna_ac\",\"unit\":\"V\","
      "\"frequency_hz\":1000,\"minimum\":0.59,\"maximum\":0.61},"
      "{\"id\":\"ac_vout_fail\",\"quantity\":\"voltage\",\"subject_kind\":"
      "\"net\","
      "\"subject\":\"VOUT\",\"check\":\"mna_ac\",\"unit\":\"V\","
      "\"frequency_hz\":1000,\"minimum\":0.70,\"maximum\":0.80},"
      "{\"id\":\"tran_vout_pass\",\"quantity\":\"voltage\",\"subject_kind\":"
      "\"net\",\"subject\":\"VOUT\",\"check\":\"mna_tran\",\"unit\":\"V\","
      "\"time_step_s\":0.00001,\"stop_time_s\":0.002,\"minimum\":2.39,"
      "\"maximum\":3.61},"
      "{\"id\":\"tran_vout_fail\",\"quantity\":\"voltage\",\"subject_kind\":"
      "\"net\",\"subject\":\"VOUT\",\"check\":\"mna_tran\",\"unit\":\"V\","
      "\"time_step_s\":0.00001,\"stop_time_s\":0.002,\"minimum\":2.70,"
      "\"maximum\":3.30}],"
      "\"constraints\":[{\"id\":\"two_layers\",\"kind\":\"layer_count\","
      "\"subject\":\"board\",\"value\":\"2\",\"unit\":\"count\",\"mandatory\":"
      "true}],"
      "\"design\":%s}",
      design_json);
  assert(envelope_length > 0 && (size_t)envelope_length < sizeof(envelope));
  assert(copper_r3_parse(&run_arena, envelope, (size_t)envelope_length,
                         &r3_intent, &error) == COPPER_R3_OK);
  assert(r3_intent.has_design);
  assert(copper_r3_readiness(&r3_intent) == COPPER_R3_READY);

  memset(&pipeline_options, 0, sizeof(pipeline_options));
  pipeline_options.catalogues = &catalogue_view;
  pipeline_options.catalogue_count = 1u;
  pipeline_options.model_templates = &model;
  pipeline_options.model_template_count = 1u;
  assert(copper_r3_pipeline_run(&run_arena, &r3_intent, &pipeline_options,
                                &result) == COPPER_R3_OK);
  assert(result.pipeline_executed && result.design_adapted);
  assert(result.pipeline_status == COPPER_DESIGN_PIPELINE_OK);
  assert(result.pipeline.engineering.simulation_converged);

  assert(result.requirement_count == 7u);

  assert(result.requirements[0].verdict == COPPER_R3_VERDICT_PASS);
  assert(result.requirements[1].verdict == COPPER_R3_VERDICT_PASS);
  assert(result.requirements[2].verdict == COPPER_R3_VERDICT_UNVERIFIED);

  /* AC: 1 V source through the 1k/1.5k divider gives about 0.6 V. */
  assert(result.requirements[3].verdict == COPPER_R3_VERDICT_PASS);
  assert(result.requirements[3].has_actual);
  assert(result.requirements[3].actual_minimum > 590000.0);
  assert(result.requirements[3].actual_minimum < 610000.0);

  assert(result.requirements[4].verdict == COPPER_R3_VERDICT_FAIL);
  assert(result.requirements[4].has_actual);

  /* Transient: 5 V offset, 1 V amplitude, divided by 1k/1.5k. */
  assert(result.requirements[5].verdict == COPPER_R3_VERDICT_PASS);
  assert(result.requirements[5].has_actual);
  assert(result.requirements[5].actual_minimum >= 2390000.0);
  assert(result.requirements[5].actual_maximum <= 3610000.0);

  assert(result.requirements[6].verdict == COPPER_R3_VERDICT_FAIL);
  assert(result.requirements[6].has_actual);

  assert(strstr(result.requirements[2].message, "verified source provenance") !=
         NULL);
  assert(result.requirements[0].actual_minimum > 2990000.0 &&
         result.requirements[0].actual_minimum < 3010000.0);
  assert(result.requirements[1].actual_minimum > 1990.0 &&
         result.requirements[1].actual_minimum < 2010.0);
  assert(result.constraint_count == 1u);
  assert(result.constraints[0].verdict == COPPER_R3_VERDICT_UNVERIFIED);
  assert(result.constraints[0].message != NULL);
  assert(result.pass_count == 4u);
  assert(result.fail_count == 2u);
  /* The third requirement is unverified until its catalogue provenance is
     promoted by the trusted source-review workflow. */
  assert(result.unverified_count == 2u);
  assert(result.pipeline.intent->dfm.layer_count == 2u);

  /* A catalogue result becomes checkable only when its own source record is
     marked verified by the trusted catalogue workflow. */
  for (size_t pi = 0u; pi < catalogue.part_count; ++pi) {
    PartRecord *part = &catalogue.parts[pi];
    if (strcmp(part->id, "pipeline_resistor_1k") != 0)
      continue;
    part->identity_source.status = PART_SOURCE_VERIFIED;
    part->identity_source.url = "https://example.invalid/identity";
    part->identity_source.document = "R3 synthetic verification fixture";
    part->identity_source.verified_by = "R3 test harness";
    part->identity_source.verified_on = "2026-11-27";
    for (size_t ri = 0u; ri < part->rating_count; ++ri) {
      PartRating *rating = &part->ratings[ri];
      rating->source.status = PART_SOURCE_VERIFIED;
      rating->source.verified_by = "R3 test harness";
      rating->source.verified_on = "2026-11-27";
    }
  }
  Arena verified_run_arena;
  CopperR3PipelineResult verified_result;
  arena_init(&verified_run_arena, 262144u);
  assert(copper_r3_pipeline_run(&verified_run_arena, &r3_intent,
                                &pipeline_options,
                                &verified_result) == COPPER_R3_OK);
  assert(verified_result.requirements[2].verdict == COPPER_R3_VERDICT_PASS);
  assert(verified_result.pass_count == 5u);
  assert(verified_result.fail_count == 2u);
  /* The DFM-layer constraint remains UNVERIFIED until a physical PCB exists. */
  assert(verified_result.unverified_count == 1u);
  arena_destroy(&verified_run_arena);

  /* A non-mandatory DFM preference must not overwrite an explicit design
     value or turn the pipeline into a hard conflict. */
  r3_intent.design.dfm.layer_count = 4u;
  r3_intent.design.dfm_was_supplied = true;
  r3_intent.constraints[0].mandatory = false;
  Arena soft_preference_arena;
  CopperR3PipelineResult soft_preference_result;
  arena_init(&soft_preference_arena, 262144u);
  assert(copper_r3_pipeline_run(&soft_preference_arena, &r3_intent,
                                &pipeline_options,
                                &soft_preference_result) == COPPER_R3_OK);
  assert(soft_preference_result.pipeline.intent->dfm.layer_count == 4u);
  assert(soft_preference_result.constraints[0].verdict ==
         COPPER_R3_VERDICT_UNVERIFIED);
  arena_destroy(&soft_preference_arena);

  arena_destroy(&run_arena);
  arena_destroy(&file_arena);
}

static void test_readiness_blocks_pipeline_execution(void) {
  static const char json[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"original_request\":\"Need a sensor "
      "board.\",\"extraction_complete\":true,"
      "\"assumptions\":[{\"id\":\"sensor\",\"statement\":\"Assume a "
      "sensor\",\"required_to_proceed\":true}],"
      "\"clarifications\":[{\"id\":\"sensor_kind\",\"question\":\"Which "
      "sensor?\",\"blocking\":true}],"
      "\"design\":{}}";
  Arena arena;
  CopperR3Intent intent;
  CopperR3PipelineResult result;
  CopperR3Error error;
  CopperDesignPipelineOptions options;
  arena_init(&arena, 16384u);
  memset(&options, 0, sizeof(options));
  assert(copper_r3_parse(&arena, json, sizeof(json) - 1u, &intent, &error) ==
         COPPER_R3_ERR_SCHEMA);
  /* A nested design must be a valid Copper design-intent object; no placeholder
     or empty design is accepted as a path to the synthesis engine. */
  arena_reset(&arena);
  static const char gate_only[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"original_request\":\"Need a sensor "
      "board.\",\"extraction_complete\":true,"
      "\"assumptions\":[{\"id\":\"sensor\",\"statement\":\"Assume a "
      "sensor\",\"required_to_proceed\":true}],"
      "\"clarifications\":[{\"id\":\"sensor_kind\",\"question\":\"Which "
      "sensor?\",\"blocking\":true}]}";
  assert(copper_r3_parse(&arena, gate_only, sizeof(gate_only) - 1u, &intent,
                         &error) == COPPER_R3_OK);
  assert(copper_r3_pipeline_run(&arena, &intent, &options, &result) ==
         COPPER_R3_ERR_CONFLICT);
  assert(!result.pipeline_executed);
  assert(result.readiness == COPPER_R3_NEEDS_CLARIFICATION);
  arena_destroy(&arena);
}

static void test_assumption_and_clarification_events_survive_reopen(void) {
  static const char json[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"source_language\":\"en\",\"original_request\":\"Build a board with an "
      "external 12 V supply.\","
      "\"extraction_complete\":true,"
      "\"assumptions\":[{\"id\":\"input_supply\",\"statement\":\"Input is 12 V "
      "nominal\",\"state\":\"proposed\",\"required_to_proceed\":true}],"
      "\"clarifications\":[{\"id\":\"polarity\",\"question\":\"Confirm the "
      "input connector polarity\",\"blocking\":true}]}";
  char parent[FS_PATH_MAX];
  char root[FS_PATH_MAX];
  Arena project_arena, intent_arena, replay_arena;
  CopperProject project;
  CopperProjectCreateOptions create_options;
  CopperProjectError project_error;
  CopperDesignState state = {0};
  CopperDesignStateError state_error;
  CopperR3Intent intent, replayed;
  CopperR3Error r3_error;
  uint64_t revision = 0u;

  assert(fs_get_current_directory(parent, sizeof(parent)) == FS_OK);
  int written = snprintf(root, sizeof(root), "%s/copper_r3_state_%lld", parent,
                         (long long)time(NULL));
  assert(written > 0 && (size_t)written < sizeof(root));
  assert(fs_create_directories(root) == FS_OK);

  arena_init(&project_arena, 32768u);
  arena_init(&intent_arena, 32768u);
  arena_init(&replay_arena, 32768u);
  memset(&create_options, 0, sizeof(create_options));
  create_options.parent_directory = root;
  create_options.project_name = "R3Lifecycle";
  create_options.create_copper_workspace = true;
  assert(copper_project_create(&project_arena, &create_options, &project,
                               &project_error) == COPPER_PROJECT_OK);
  assert(copper_design_state_open(&state, &project, true, &state_error) ==
         COPPER_DESIGN_STATE_OK);
  assert(copper_design_state_create_candidate(
             &state, &revision, &state_error) == COPPER_DESIGN_STATE_OK);
  assert(revision > 0u);

  assert(copper_r3_parse(&intent_arena, json, sizeof(json) - 1u, &intent,
                         &r3_error) == COPPER_R3_OK);
  assert(copper_r3_readiness(&intent) == COPPER_R3_NEEDS_CLARIFICATION);
  assert(copper_r3_assumption_set_state(&intent, "input_supply",
                                        COPPER_R3_ASSUMPTION_CONFIRMED, "user",
                                        &state, &r3_error) == COPPER_R3_OK);
  assert(copper_r3_clarification_resolve(&intent_arena, &intent, "polarity",
                                         "Pin 1 is VIN; pin 2 is GND", "user",
                                         &state, &r3_error) == COPPER_R3_OK);
  assert(copper_r3_readiness(&intent) == COPPER_R3_READY);
  assert(copper_design_state_event_count(&state) == 2u);
  assert(copper_r3_assumption_set_state(
             &intent, "input_supply", COPPER_R3_ASSUMPTION_REJECTED, "user",
             &state, &r3_error) == COPPER_R3_ERR_CONFLICT);
  assert(copper_r3_clarification_resolve(&intent_arena, &intent, "polarity",
                                         "another answer", "user", &state,
                                         &r3_error) == COPPER_R3_ERR_CONFLICT);

  copper_design_state_close(&state);
  assert(copper_design_state_open(&state, &project, false, &state_error) ==
         COPPER_DESIGN_STATE_OK);
  assert(copper_r3_parse(&replay_arena, json, sizeof(json) - 1u, &replayed,
                         &r3_error) == COPPER_R3_OK);
  assert(replayed.assumptions[0].state == COPPER_R3_ASSUMPTION_PROPOSED);
  assert(!replayed.clarifications[0].resolved);
  assert(copper_r3_replay_design_state_events(&replayed, &state,
                                              COPPER_DESIGN_STATE_CANDIDATE,
                                              &r3_error) == COPPER_R3_OK);
  assert(replayed.assumptions[0].state == COPPER_R3_ASSUMPTION_CONFIRMED);
  assert(replayed.clarifications[0].resolved);
  assert(strcmp(replayed.clarifications[0].resolution,
                "Pin 1 is VIN; pin 2 is GND") == 0);
  assert(copper_r3_readiness(&replayed) == COPPER_R3_READY);
  CopperR3Intent committed_view;
  Arena committed_arena;
  arena_init(&committed_arena, 32768u);
  assert(copper_r3_parse(&committed_arena, json, sizeof(json) - 1u,
                         &committed_view, &r3_error) == COPPER_R3_OK);
  assert(copper_r3_replay_design_state_events(&committed_view, &state,
                                              COPPER_DESIGN_STATE_COMMITTED,
                                              &r3_error) == COPPER_R3_OK);
  assert(committed_view.assumptions[0].state == COPPER_R3_ASSUMPTION_PROPOSED);
  assert(!committed_view.clarifications[0].resolved);
  arena_destroy(&committed_arena);

  copper_design_state_close(&state);
  arena_destroy(&replay_arena);
  arena_destroy(&intent_arena);
  arena_destroy(&project_arena);
  assert(fs_remove_tree(root) == FS_OK);
}

static void test_r3_evaluations_are_persisted_as_candidate_evidence(void) {
  char parent[FS_PATH_MAX];
  char root[FS_PATH_MAX];
  Arena project_arena, file_arena, run_arena;
  CopperProject project;
  CopperProjectCreateOptions create_options;
  CopperProjectError project_error;
  CopperDesignState state = {0};
  CopperDesignStateError state_error;
  CopperR3Intent intent;
  CopperR3PipelineResult result;
  CopperR3Error error;
  PartCatalogue catalogue;
  PartCatalogueError catalogue_error;
  DesignCatalogueView catalogue_view;
  CopperDesignPipelineOptions options;
  CopperDesignPipelineModelTemplate model = source_model();
  char catalogue_path[4096], design_path[4096], design_json[32768];
  char envelope[65536];
  size_t design_length = 0u;
  uint64_t revision = 0u;

  assert(fs_get_current_directory(parent, sizeof(parent)) == FS_OK);
  int written = snprintf(root, sizeof(root), "%s/copper_r3_evidence_%lld",
                         parent, (long long)time(NULL));
  assert(written > 0 && (size_t)written < sizeof(root));
  assert(fs_create_directories(root) == FS_OK);
  arena_init(&project_arena, 32768u);
  arena_init(&file_arena, 32768u);
  arena_init(&run_arena, 262144u);

  memset(&create_options, 0, sizeof(create_options));
  create_options.parent_directory = root;
  create_options.project_name = "R3Evidence";
  create_options.create_copper_workspace = true;
  assert(copper_project_create(&project_arena, &create_options, &project,
                               &project_error) == COPPER_PROJECT_OK);
  assert(copper_design_state_open(&state, &project, true, &state_error) ==
         COPPER_DESIGN_STATE_OK);
  assert(copper_design_state_create_candidate(
             &state, &revision, &state_error) == COPPER_DESIGN_STATE_OK);
  assert(revision > 0u);

  (void)snprintf(catalogue_path, sizeof(catalogue_path),
                 "%s/tests/fixtures/design_pipeline/parts.sx",
                 COPPER_TEST_SOURCE_DIR);
  (void)snprintf(design_path, sizeof(design_path),
                 "%s/examples/voltage_divider_mna.intent.json",
                 COPPER_TEST_SOURCE_DIR);
  assert(part_catalogue_parse_file(&file_arena, catalogue_path, &catalogue,
                                   &catalogue_error) == PART_CATALOGUE_OK);
  memset(&catalogue_view, 0, sizeof(catalogue_view));
  catalogue_view.catalogue = &catalogue;
  catalogue_view.source = DESIGN_CATALOGUE_USER;
  catalogue_view.name = "r3-evidence-test";
  catalogue_view.priority = 200;
  assert(
      read_file(design_path, design_json, sizeof(design_json), &design_length));
  int envelope_length = snprintf(
      envelope, sizeof(envelope),
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"source_language\":\"en\",\"original_request\":\"Build the divider\","
      "\"extraction_complete\":true,\"requirements\":["
      "{\"id\":\"vout\",\"quantity\":\"voltage\",\"subject_kind\":\"net\","
      "\"subject\":\"VOUT\",\"check\":\"mna_dc\",\"unit\":\"V\",\"minimum\":2."
      "99,\"maximum\":3.01}],"
      "\"design\":%s}",
      design_json);
  assert(envelope_length > 0 && (size_t)envelope_length < sizeof(envelope));
  assert(copper_r3_parse(&run_arena, envelope, (size_t)envelope_length, &intent,
                         &error) == COPPER_R3_OK);

  memset(&options, 0, sizeof(options));
  options.catalogues = &catalogue_view;
  options.catalogue_count = 1u;
  options.model_templates = &model;
  options.model_template_count = 1u;
  options.design_state = &state;
  assert(copper_r3_pipeline_run(&run_arena, &intent, &options, &result) ==
         COPPER_R3_OK);
  CopperEvidenceView evidence;
  assert(copper_design_state_get_evidence(
             &state, COPPER_DESIGN_STATE_CANDIDATE, "r3.requirement.vout",
             &evidence, &state_error) == COPPER_DESIGN_STATE_OK);
  assert(evidence.verdict == COPPER_EVIDENCE_VERDICT_PASS);
  assert(evidence.has_actual && evidence.actual > 2990000.0 &&
         evidence.actual < 3010000.0);

  copper_design_state_close(&state);
  arena_destroy(&run_arena);
  arena_destroy(&file_arena);
  arena_destroy(&project_arena);
  assert(fs_remove_tree(root) == FS_OK);
}

int main(void) {
  test_r3_executes_existing_pipeline_and_evaluates_dc();
  test_readiness_blocks_pipeline_execution();
  test_assumption_and_clarification_events_survive_reopen();
  test_r3_evaluations_are_persisted_as_candidate_evidence();
  return 0;
}
