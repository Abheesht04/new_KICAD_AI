#ifdef NDEBUG
#undef NDEBUG
#endif
#include "copper_r3.h"
#include "filesystem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


static void test_parse_english_intent_and_exact_units(void) {
  static const char json[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"source_language\":\"en\",\"original_request\":\"Build a 5 V sensor board from a 12 V input.\","
      "\"extraction_complete\":true,\"user_requested_autonomous_completion\":true,"
      "\"requirements\":[{\"id\":\"vout_range\",\"quantity\":\"voltage\",\"subject_kind\":\"net\",\"subject\":\"VOUT\",\"check\":\"mna_dc\",\"unit\":\"V\",\"minimum\":4.8,\"maximum\":5.2}],"
      "\"assumptions\":[{\"id\":\"input_supply\",\"statement\":\"Input supply is 12 V\",\"value\":\"12\",\"unit\":\"V\",\"state\":\"proposed\",\"required_to_proceed\":true}],"
      "\"constraints\":[{\"id\":\"board_layers\",\"kind\":\"layer_count\",\"value\":\"2\",\"unit\":\"count\",\"mandatory\":true}],"
      "\"clarifications\":[{\"id\":\"sensor_choice\",\"question\":\"Which sensor is required?\",\"blocking\":true}]}";
  Arena arena;
  CopperR3Intent intent;
  CopperR3Error error;
  arena_init(&arena, 8192u);
  assert(copper_r3_parse(&arena, json, sizeof(json) - 1u, &intent, &error) ==
         COPPER_R3_OK);
  assert(intent.requirement_count == 1u);
  assert(intent.assumption_count == 1u);
  assert(intent.constraint_count == 1u);
  assert(intent.clarification_count == 1u);
  assert(intent.requirements[0].minimum == INT64_C(4800000));
  assert(intent.requirements[0].maximum == INT64_C(5200000));
  assert(strcmp(intent.requirements[0].canonical_unit, "uV") == 0);
  assert(intent.constraints[0].canonical_value == 2);
  assert(strcmp(intent.constraints[0].canonical_unit, "count") == 0);
  assert(copper_r3_readiness(&intent) == COPPER_R3_NEEDS_CLARIFICATION);
  intent.clarifications[0].resolved = true;
  intent.clarifications[0].resolution = "Use the specified I2C temperature sensor.";
  assert(copper_r3_readiness(&intent) ==
         COPPER_R3_HAS_UNCONFIRMED_REQUIRED_ASSUMPTIONS);
  intent.assumptions[0].state = COPPER_R3_ASSUMPTION_CONFIRMED;
  assert(copper_r3_readiness(&intent) == COPPER_R3_READY);
  intent.assumptions[0].state = COPPER_R3_ASSUMPTION_REJECTED;
  assert(copper_r3_readiness(&intent) ==
         COPPER_R3_HAS_REJECTED_REQUIRED_ASSUMPTIONS);
  arena_destroy(&arena);
}

static void test_english_only_and_incompatible_checks(void) {
  static const char non_english[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"source_language\":\"fr\",\"original_request\":\"Non-English request\",\"extraction_complete\":true}";
  static const char invalid_check[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"original_request\":\"Test\",\"extraction_complete\":true,"
      "\"requirements\":[{\"id\":\"r\",\"quantity\":\"cost\",\"subject_kind\":\"design\",\"subject\":\"board\",\"check\":\"mna_dc\",\"unit\":\"INR\",\"minimum\":100}]}";
  static const char invalid_catalogue[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"original_request\":\"Test\",\"extraction_complete\":true,"
      "\"requirements\":[{\"id\":\"r\",\"quantity\":\"cost\",\"subject_kind\":\"component\",\"subject\":\"R1\",\"condition\":\"maximum\",\"check\":\"catalogue\",\"unit\":\"USD\",\"maximum\":10}]}";
  Arena arena;
  CopperR3Intent intent;
  CopperR3Error error;
  arena_init(&arena, 8192u);
  assert(copper_r3_parse(&arena, non_english, sizeof(non_english) - 1u,
                         &intent, &error) == COPPER_R3_ERR_SCHEMA);
  arena_reset(&arena);
  assert(copper_r3_parse(&arena, invalid_check, sizeof(invalid_check) - 1u,
                         &intent, &error) == COPPER_R3_ERR_CONFLICT);
  arena_reset(&arena);
  assert(copper_r3_parse(&arena, invalid_catalogue,
                         sizeof(invalid_catalogue) - 1u, &intent, &error) ==
         COPPER_R3_ERR_CONFLICT);
  arena_destroy(&arena);
}

static void test_duplicate_ids(void) {
  static const char json[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"original_request\":\"Test duplicate IDs\",\"extraction_complete\":true,"
      "\"requirements\":[{\"id\":\"r\",\"quantity\":\"voltage\",\"subject_kind\":\"net\",\"subject\":\"V\",\"check\":\"mna_dc\",\"unit\":\"V\",\"minimum\":1},{\"id\":\"r\",\"quantity\":\"voltage\",\"subject_kind\":\"net\",\"subject\":\"V\",\"check\":\"mna_dc\",\"unit\":\"V\",\"minimum\":1}]}";
  Arena arena;
  CopperR3Intent intent;
  CopperR3Error error;
  arena_init(&arena, 8192u);
  assert(copper_r3_parse(&arena, json, sizeof(json) - 1u, &intent, &error) ==
         COPPER_R3_ERR_DUPLICATE);
  arena_destroy(&arena);
}

static void test_json_cannot_claim_trusted_decisions(void) {
  static const char confirmed_assumption[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"original_request\":\"Test\",\"extraction_complete\":true,"
      "\"assumptions\":[{\"id\":\"a\",\"statement\":\"assume x\","
      "\"state\":\"confirmed\",\"required_to_proceed\":true}]}";
  static const char resolved_clarification[] =
      "{\"schema\":\"copper.r3-engineering-intent\",\"schema_version\":1,"
      "\"original_request\":\"Test\",\"extraction_complete\":true,"
      "\"clarifications\":[{\"id\":\"c\",\"question\":\"which?\","
      "\"blocking\":true,\"resolved\":true,\"resolution\":\"answer\"}]}";
  Arena arena;
  CopperR3Intent intent;
  CopperR3Error error;
  arena_init(&arena, 8192u);
  assert(copper_r3_parse(&arena, confirmed_assumption,
                         sizeof(confirmed_assumption) - 1u, &intent,
                         &error) == COPPER_R3_ERR_SCHEMA);
  arena_reset(&arena);
  assert(copper_r3_parse(&arena, resolved_clarification,
                         sizeof(resolved_clarification) - 1u, &intent,
                         &error) == COPPER_R3_ERR_SCHEMA);
  arena_destroy(&arena);
}

static void test_checked_in_english_example_parses(void) {
  char path[4096];
  char buffer[65536];
  void *file_data = NULL;
  size_t length = 0u;
  Arena arena;
  CopperR3Intent intent;
  CopperR3Error error;
  int written = snprintf(path, sizeof(path), "%s/examples/english_voltage_divider.r3.json",
                         COPPER_TEST_SOURCE_DIR);
  assert(written > 0 && (size_t)written < sizeof(path));
  assert(fs_read_file(path, &file_data, &length) == FS_OK);
  assert(file_data != NULL && length < sizeof(buffer));
  if (file_data == NULL || length >= sizeof(buffer)) {
    free(file_data);
    return;
  }
  memcpy(buffer, file_data, length);
  free(file_data);
  buffer[length] = '\0';
  arena_init(&arena, 131072u);
  assert(copper_r3_parse(&arena, buffer, length, &intent, &error) ==
         COPPER_R3_OK);
  assert(intent.has_design);
  assert(intent.requirement_count == 3u);
  assert(intent.assumption_count == 1u);
  assert(intent.constraint_count == 1u);
  assert(copper_r3_readiness(&intent) == COPPER_R3_READY);
  arena_destroy(&arena);
}

int main(void) {
  test_parse_english_intent_and_exact_units();
  test_english_only_and_incompatible_checks();
  test_duplicate_ids();
  test_json_cannot_claim_trusted_decisions();
  test_checked_in_english_example_parses();
  return 0;
}
