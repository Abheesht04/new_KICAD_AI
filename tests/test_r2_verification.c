#ifdef NDEBUG
#undef NDEBUG
#endif

#include "design_intent.h"
#include "intent_resolver.h"
#include "netlist_verify.h"
#include "part_catalogue.h"
#include "part_companion_verify.h"
#include "topology.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static PartSource verified_source(void) {
  PartSource source;
  memset(&source, 0, sizeof(source));
  source.url = "https://example.invalid/datasheet.pdf";
  source.document = "Example Datasheet";
  source.revision = "Rev A";
  source.page = 1u;
  source.status = PART_SOURCE_VERIFIED;
  source.verified_by = "r2_test_reviewer";
  source.verified_on = "2026-11-26";
  return source;
}

static bool result_has_reason(const CopperNetlistVerifyResult *result,
                              const char *reason) {
  for (size_t i = 0u; i < result->issue_count; ++i) {
    if (result->issues[i].reason_code &&
        strcmp(result->issues[i].reason_code, reason) == 0)
      return true;
  }
  return false;
}

static void build_two_terminal_topology(Arena *arena, CopperTopology *topology,
                                        const char *type_a, const char *type_b,
                                        const char *pad_a, const char *pad_b,
                                        size_t *out_net_index) {
  CopperTopologyComponentSpec comp_a = {0};
  CopperTopologyComponentSpec comp_b = {0};
  CopperTopologyPinSpec pin_a = {0};
  CopperTopologyPinSpec pin_b = {0};
  CopperTopologyNetSpec net = {0};
  size_t net_index = 0u;

  comp_a.reference = "J1";
  comp_b.reference = "U1";
  pin_a.number = "1";
  pin_a.name = "A";
  pin_a.electrical_type = type_a;
  pin_a.footprint_pad = pad_a;
  pin_b.number = "1";
  pin_b.name = "B";
  pin_b.electrical_type = type_b;
  pin_b.footprint_pad = pad_b;
  net.code = "1";
  net.name = "N1";
  net.net_class = "Default";

  assert(copper_topology_init(arena, 2u, 2u, 1u, 2u, topology) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_component(topology, &comp_a, &pin_a, 1u, NULL) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_component(topology, &comp_b, &pin_b, 1u, NULL) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_net(topology, &net, &net_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(topology, "J1", "1", net_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(topology, "U1", "1", net_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_validate(topology) == COPPER_TOPOLOGY_OK);
  if (out_net_index)
    *out_net_index = net_index;
}

static void test_netlist_output_output_conflict(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  arena_init(&arena, 2048u);
  build_two_terminal_topology(&arena, &topology, "output", "output", "1", "1",
                              NULL);
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_FAIL);
  assert(result.fail_count > 0u);
  assert(result_has_reason(&result, "ELECTRICAL_PIN_TYPE_CONFLICT"));
  arena_destroy(&arena);
}

static void test_netlist_input_without_driver(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  arena_init(&arena, 2048u);
  build_two_terminal_topology(&arena, &topology, "input", "passive", "1", "1",
                              NULL);
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_FAIL);
  assert(result_has_reason(&result, "INPUT_HAS_NO_DRIVER"));
  arena_destroy(&arena);
}

static void test_netlist_output_to_input_passes(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  arena_init(&arena, 2048u);
  build_two_terminal_topology(&arena, &topology, "output", "input", "1", "1",
                              NULL);
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_PASS);
  assert(result.fail_count == 0u);
  assert(result.unverified_count == 0u);
  arena_destroy(&arena);
}

static void test_open_collector_is_not_guaranteed_driver(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  arena_init(&arena, 2048u);
  build_two_terminal_topology(&arena, &topology, "open_collector", "input", "1",
                              "1", NULL);
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_FAIL);
  assert(result_has_reason(&result, "INPUT_HAS_NO_DRIVER"));
  arena_destroy(&arena);
}

static void test_unknown_electrical_type_is_unverified(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  arena_init(&arena, 2048u);
  build_two_terminal_topology(&arena, &topology, "future_pin_type", "passive",
                              "1", "1", NULL);
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_UNVERIFIED);
  assert(result_has_reason(&result, "PIN_ELECTRICAL_TYPE_UNRECOGNIZED"));
  arena_destroy(&arena);
}

static void test_missing_footprint_pad_mapping_fails(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  arena_init(&arena, 2048u);
  build_two_terminal_topology(&arena, &topology, "passive", "passive", NULL,
                              "1", NULL);
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_FAIL);
  assert(result_has_reason(&result, "FOOTPRINT_PAD_MAPPING_MISSING"));
  arena_destroy(&arena);
}

static void test_single_terminal_net_policy_warns(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  CopperTopologyComponentSpec component = {0};
  CopperTopologyPinSpec pin = {0};
  CopperTopologyNetSpec net = {0};
  size_t net_index = 0u;

  component.reference = "TP1";
  pin.number = "1";
  pin.electrical_type = "passive";
  pin.footprint_pad = "1";
  net.name = "TEST_POINT";

  arena_init(&arena, 2048u);
  assert(copper_topology_init(&arena, 1u, 1u, 1u, 1u, &topology) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_component(&topology, &component, &pin, 1u, NULL) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_net(&topology, &net, &net_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "TP1", "1", net_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_PASS);
  assert(result.warning_count == 1u);
  assert(result_has_reason(&result, "NET_HAS_ONE_TERMINAL"));
  arena_destroy(&arena);
}

static void test_netlist_pin_pair_regression_matrix(void) {
  struct PairCase {
    const char *type_a;
    const char *type_b;
    CopperNetlistVerifyStatus expected;
    const char *reason;
  };
  static const struct PairCase cases[] = {
      {"output", "output", COPPER_NETLIST_VERIFY_FAIL,
       "ELECTRICAL_PIN_TYPE_CONFLICT"},
      {"output", "power_out", COPPER_NETLIST_VERIFY_FAIL,
       "ELECTRICAL_PIN_TYPE_CONFLICT"},
      {"power_out", "power_out", COPPER_NETLIST_VERIFY_FAIL,
       "ELECTRICAL_PIN_TYPE_CONFLICT"},
      {"input", "passive", COPPER_NETLIST_VERIFY_FAIL, "INPUT_HAS_NO_DRIVER"},
      {"input", "input", COPPER_NETLIST_VERIFY_FAIL, "INPUT_HAS_NO_DRIVER"},
      {"input", "bidirectional", COPPER_NETLIST_VERIFY_FAIL,
       "INPUT_HAS_NO_DRIVER"},
      {"input", "tri_state", COPPER_NETLIST_VERIFY_FAIL, "INPUT_HAS_NO_DRIVER"},
      {"input", "open_collector", COPPER_NETLIST_VERIFY_FAIL,
       "INPUT_HAS_NO_DRIVER"},
      {"input", "open_emitter", COPPER_NETLIST_VERIFY_FAIL,
       "INPUT_HAS_NO_DRIVER"},
      {"input", "free", COPPER_NETLIST_VERIFY_FAIL, "INPUT_HAS_NO_DRIVER"},
      {"power_in", "passive", COPPER_NETLIST_VERIFY_FAIL,
       "POWER_INPUT_HAS_NO_SOURCE"},
      {"power_in", "power_in", COPPER_NETLIST_VERIFY_FAIL,
       "POWER_INPUT_HAS_NO_SOURCE"},
      {"output", "power_in", COPPER_NETLIST_VERIFY_FAIL,
       "POWER_INPUT_HAS_NO_SOURCE"},
      {"output", "input", COPPER_NETLIST_VERIFY_PASS, NULL},
      {"power_out", "input", COPPER_NETLIST_VERIFY_PASS, NULL},
      {"power_out", "power_in", COPPER_NETLIST_VERIFY_PASS, NULL},
      {"passive", "passive", COPPER_NETLIST_VERIFY_PASS, NULL},
      {"bidirectional", "passive", COPPER_NETLIST_VERIFY_PASS, NULL},
      {"tri_state", "passive", COPPER_NETLIST_VERIFY_PASS, NULL},
      {"unknown_future_type", "passive", COPPER_NETLIST_VERIFY_UNVERIFIED,
       "PIN_ELECTRICAL_TYPE_UNRECOGNIZED"},
      {"unspecified", "passive", COPPER_NETLIST_VERIFY_UNVERIFIED,
       "PIN_ELECTRICAL_TYPE_UNSPECIFIED"}};

  for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    Arena arena;
    CopperTopology topology;
    CopperNetlistVerifyResult result;
    CopperNetlistVerifyOptions options =
        copper_netlist_verify_default_options();
    arena_init(&arena, 2048u);
    build_two_terminal_topology(&arena, &topology, cases[i].type_a,
                                cases[i].type_b, "1", "1", NULL);
    CopperNetlistVerifyStatus status =
        copper_netlist_verify(&arena, &topology, &options, &result);
    assert(status == cases[i].expected);
    if (cases[i].reason)
      assert(result_has_reason(&result, cases[i].reason));
    if (status == COPPER_NETLIST_VERIFY_PASS)
      assert(result.fail_count == 0u && result.unverified_count == 0u);
    if (status == COPPER_NETLIST_VERIFY_FAIL)
      assert(result.fail_count == 1u);
    arena_destroy(&arena);
  }
}

static void test_external_power_source_confirmation_and_binding(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  size_t net_index = 0u;
  arena_init(&arena, 2048u);
  build_two_terminal_topology(&arena, &topology, "passive", "power_in", "1",
                              "1", &net_index);
  CopperTopologyNet *net = &topology.nets[net_index];
  net->has_source = true;
  net->source_kind = "external_power";
  net->source_reference = "J1";
  net->source_pin = "1";
  net->source_description = "External input";
  net->source_user_confirmed = false;
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_UNVERIFIED);
  assert(result_has_reason(&result, "EXTERNAL_SOURCE_UNCONFIRMED"));

  net->source_user_confirmed = true;
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_PASS);

  net->source_pin = "99";
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_FAIL);
  assert(result_has_reason(&result, "EXTERNAL_SOURCE_NOT_ON_NET"));
  arena_destroy(&arena);
}

static void test_no_connect_electrical_type_cannot_be_net_connected(void) {
  Arena arena;
  CopperTopology topology;
  CopperNetlistVerifyResult result;
  CopperNetlistVerifyOptions options = copper_netlist_verify_default_options();
  arena_init(&arena, 2048u);
  build_two_terminal_topology(&arena, &topology, "no_connect", "passive", "1",
                              "1", NULL);
  assert(copper_netlist_verify(&arena, &topology, &options, &result) ==
         COPPER_NETLIST_VERIFY_FAIL);
  assert(result_has_reason(&result, "NO_CONNECT_TYPE_CONNECTED"));
  arena_destroy(&arena);
}

static void test_external_source_intent_confirmation_api(void) {
  static const char json[] =
      "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
      "\"components\":[{\"reference\":\"J1\"},{\"reference\":\"U1\"}],"
      "\"nets\":[{\"name\":\"VIN\",\"purpose\":\"power\","
      "\"source\":{\"kind\":\"external_power\",\"reference\":\"J1\","
      "\"pin\":\"1\",\"user_confirmed\":false}}],"
      "\"connections\":[{\"reference\":\"J1\",\"pin\":\"1\",\"net\":\"VIN\"},"
      "{\"reference\":\"U1\",\"pin\":\"1\",\"net\":\"VIN\"}]}";
  static const char untrusted_json[] =
      "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
      "\"components\":[{\"reference\":\"J1\"}],"
      "\"nets\":[{\"name\":\"VIN\",\"source\":{"
      "\"kind\":\"external_power\",\"reference\":\"J1\",\"pin\":\"1\","
      "\"user_confirmed\":true}}],"
      "\"connections\":[{\"reference\":\"J1\",\"pin\":\"1\",\"net\":\"VIN\"}]}";

  Arena arena;
  CopperDesignIntent intent;
  CopperDesignIntentError error;
  arena_init(&arena, 4096u);
  assert(copper_design_intent_parse(&arena, json, sizeof(json) - 1u, &intent,
                                    &error) == COPPER_INTENT_OK);
  assert(intent.nets[0].has_source);
  assert(!intent.nets[0].source_user_confirmed);
  assert(!copper_design_intent_confirm_external_source(&intent, "VIN", "J1",
                                                       "99"));
  assert(
      copper_design_intent_confirm_external_source(&intent, "VIN", "J1", "1"));
  assert(intent.nets[0].source_user_confirmed);
  assert(
      !copper_design_intent_confirm_external_source(&intent, "VIN", "J1", "1"));
  arena_destroy(&arena);

  arena_init(&arena, 4096u);
  assert(copper_design_intent_parse(&arena, untrusted_json,
                                    sizeof(untrusted_json) - 1u, &intent,
                                    &error) == COPPER_INTENT_ERR_CONFLICT);
  arena_destroy(&arena);
}

static void setup_companion_case(
    Arena *arena, CopperDesignIntent *intent,
    CopperIntentResolution *resolution,
    CopperIntentComponent intent_components[2],
    CopperIntentResolvedComponent resolved_components[2],
    DesignResolveCandidate candidates[2], PartRecord *owner_part,
    PartRecord *candidate_part, PartCompanionRequirement *requirement,
    PartPinMap owner_pins[2], PartPinMap candidate_pins[2], PartRating *rating,
    bool include_candidate, bool wrong_return_net,
    PartSource candidate_rating_source, PartSource requirement_source) {
  static const char *const owner_ref = "U1";
  static const char *const candidate_ref = "C1";
  static const char *const input_net = "VIN";
  static const char *const return_net = "GND";
  static const char *const wrong_net = "OTHER";
  static const char *const cap_pin1_net = "VIN";

  (void)arena;
  memset(intent, 0, sizeof(*intent));
  memset(resolution, 0, sizeof(*resolution));
  memset(intent_components, 0, 2u * sizeof(*intent_components));
  memset(resolved_components, 0, 2u * sizeof(*resolved_components));
  memset(candidates, 0, 2u * sizeof(*candidates));
  memset(owner_part, 0, sizeof(*owner_part));
  memset(candidate_part, 0, sizeof(*candidate_part));
  memset(requirement, 0, sizeof(*requirement));
  memset(owner_pins, 0, 2u * sizeof(*owner_pins));
  memset(candidate_pins, 0, 2u * sizeof(*candidate_pins));
  memset(rating, 0, sizeof(*rating));

  owner_pins[0].terminal = "VIN";
  owner_pins[0].symbol_pin = "1";
  owner_pins[0].footprint_pad = "1";
  owner_pins[1].terminal = "GND";
  owner_pins[1].symbol_pin = "2";
  owner_pins[1].footprint_pad = "2";

  candidate_pins[0].terminal = "A";
  candidate_pins[0].symbol_pin = "1";
  candidate_pins[0].footprint_pad = "1";
  candidate_pins[1].terminal = "B";
  candidate_pins[1].symbol_pin = "2";
  candidate_pins[1].footprint_pad = "2";

  owner_part->id = "test_regulator";
  owner_part->kind = PART_KIND_IC;
  owner_part->pins = owner_pins;
  owner_part->pin_count = 2u;
  owner_part->identity_source = verified_source();
  owner_part->companion_metadata_status =
      PART_COMPANION_METADATA_COMPLETE_VERIFIED;
  owner_part->companion_metadata_source = verified_source();
  owner_part->companion_requirements = requirement;
  owner_part->companion_requirement_count = 1u;

  candidate_part->id = "test_capacitor";
  candidate_part->kind = PART_KIND_CAPACITOR;
  candidate_part->pins = candidate_pins;
  candidate_part->pin_count = 2u;
  candidate_part->identity_source = verified_source();
  candidate_part->companion_metadata_status =
      PART_COMPANION_METADATA_COMPLETE_VERIFIED;
  candidate_part->companion_metadata_source = verified_source();
  candidate_part->ratings = rating;
  candidate_part->rating_count = 1u;

  rating->name = PART_RATING_CAPACITANCE;
  rating->bound = PART_BOUND_MINIMUM;
  rating->value = 1000000;
  rating->unit = PART_UNIT_PF;
  rating->source = candidate_rating_source;

  requirement->id = "input_bypass_capacitor";
  requirement->kind = PART_KIND_CAPACITOR;
  requirement->rating = PART_RATING_CAPACITANCE;
  requirement->minimum_value = 1000000;
  requirement->unit = PART_UNIT_PF;
  requirement->anchor_symbol_pin = "1";
  requirement->companion_symbol_pin = "1";
  requirement->return_anchor_symbol_pin = "2";
  requirement->return_companion_symbol_pin = "2";
  requirement->minimum_count = 1u;
  requirement->max_distance_nm = 3000000;
  requirement->net_relation = PART_COMPANION_NET_SAME_AS_ANCHOR;
  requirement->source = requirement_source;

  intent_components[0].reference = owner_ref;
  intent_components[1].reference = candidate_ref;
  intent->components = intent_components;
  intent->component_count = include_candidate ? 2u : 1u;

  static CopperIntentConnection connections[4];
  memset(connections, 0, sizeof(connections));
  connections[0].reference = owner_ref;
  connections[0].pin = "1";
  connections[0].net = input_net;
  connections[1].reference = owner_ref;
  connections[1].pin = "2";
  connections[1].net = return_net;
  connections[2].reference = candidate_ref;
  connections[2].pin = "1";
  connections[2].net = cap_pin1_net;
  connections[3].reference = candidate_ref;
  connections[3].pin = "2";
  connections[3].net = wrong_return_net ? wrong_net : return_net;
  intent->connections = connections;
  intent->connection_count = include_candidate ? 4u : 2u;

  candidates[0].part = owner_part;
  candidates[1].part = candidate_part;
  resolved_components[0].selected = &candidates[0];
  resolved_components[1].selected = &candidates[1];
  resolution->components = resolved_components;
  resolution->component_count = include_candidate ? 2u : 1u;
}

static PartCompanionVerifyStatus
run_companion_case(bool include_candidate, bool wrong_return_net,
                   PartSource candidate_rating_source,
                   PartSource requirement_source,
                   PartCompanionVerifyResult *out, bool *out_connectivity) {
  Arena arena;
  CopperDesignIntent intent;
  CopperIntentResolution resolution;
  CopperIntentComponent intent_components[2];
  CopperIntentResolvedComponent resolved_components[2];
  DesignResolveCandidate candidates[2];
  PartRecord owner_part;
  PartRecord candidate_part;
  PartCompanionRequirement requirement;
  PartPinMap owner_pins[2];
  PartPinMap candidate_pins[2];
  PartRating rating;

  arena_init(&arena, 4096u);
  setup_companion_case(
      &arena, &intent, &resolution, intent_components, resolved_components,
      candidates, &owner_part, &candidate_part, &requirement, owner_pins,
      candidate_pins, &rating, include_candidate, wrong_return_net,
      candidate_rating_source, requirement_source);
  PartCompanionVerifyStatus status =
      part_companion_verify(&arena, &intent, &resolution, out);
  if (out_connectivity)
    *out_connectivity = out->connectivity_passed;
  /* Copy scalar assertions before the arena is destroyed. */
  if (out->issue_count) {
    /* Verify the verifier's result storage was arena-owned and populated. */
    assert(out->issues != NULL);
  }
  /* Do not return a dangling pointer after releasing the result arena. */
  out->issues = NULL;
  out->issue_count = 0u;
  out->issue_capacity = 0u;
  arena_destroy(&arena);
  return status;
}

static void prepare_companion_board(Board *board, BoardFootprint footprints[2],
                                    BoardPad pads[4], G2Nm companion_x,
                                    bool companion_placed) {
  memset(board, 0, sizeof(*board));
  memset(footprints, 0, 2u * sizeof(*footprints));
  memset(pads, 0, 4u * sizeof(*pads));

  footprints[0] = (BoardFootprint){.reference = "U1",
                                   .pos = {0, 0},
                                   .placed = true,
                                   .first_pad = 0u,
                                   .pad_count = 2u};

  footprints[1] = (BoardFootprint){.reference = "C1",
                                   .pos = {companion_x, 0},
                                   .placed = companion_placed,
                                   .first_pad = 2u,
                                   .pad_count = 2u};

  pads[0] = (BoardPad){.footprint = 0u, .number = "1", .pos = {0, 0}};

  pads[1] = (BoardPad){.footprint = 0u, .number = "2", .pos = {0, 1000000}};

  pads[2] = (BoardPad){.footprint = 1u, .number = "1", .pos = {companion_x, 0}};

  pads[3] =
      (BoardPad){.footprint = 1u, .number = "2", .pos = {companion_x, 1000000}};

  board->footprints = footprints;
  board->footprint_count = 2u;
  board->pads = pads;
  board->pad_count = 4u;
}

static PartCompanionVerifyStatus
run_placed_companion_case(G2Nm companion_x, bool companion_placed,
                          PartCompanionVerifyResult *out) {
  Arena arena;

  CopperDesignIntent intent;
  CopperIntentResolution resolution;

  CopperIntentComponent intent_components[2];
  CopperIntentResolvedComponent resolved_components[2];
  DesignResolveCandidate candidates[2];

  PartRecord owner_part;
  PartRecord candidate_part;

  PartCompanionRequirement requirement;
  PartPinMap owner_pins[2];
  PartPinMap candidate_pins[2];
  PartRating rating;

  Board board;
  BoardFootprint footprints[2];
  BoardPad pads[4];

  PartSource source = verified_source();

  arena_init(&arena, 16384u);

  setup_companion_case(&arena, &intent, &resolution, intent_components,
                       resolved_components, candidates, &owner_part,
                       &candidate_part, &requirement, owner_pins,
                       candidate_pins, &rating, true, false, source, source);

  prepare_companion_board(&board, footprints, pads, companion_x,
                          companion_placed);

  PartCompanionVerifyStatus status =
      part_companion_verify_placed(&arena, &intent, &resolution, &board, out);

  if (out->issue_count)
    assert(out->issues != NULL);

  /* Result issues are arena-owned. Keep scalar evidence only. */
  out->issues = NULL;
  out->issue_count = 0u;
  out->issue_capacity = 0u;

  arena_destroy(&arena);

  return status;
}

static void test_companion_placed_within_max_distance_passes(void) {
  PartCompanionVerifyResult result;

  assert(run_placed_companion_case(2500000, true, &result) ==
         PART_COMPANION_VERIFY_PASS);

  assert(result.satisfied_requirement_count == 1u);
  assert(result.placement_pending_count == 0u);
  assert(result.placement_verified);
  assert(result.passed);
}

static void test_companion_placed_beyond_max_distance_fails(void) {
  PartCompanionVerifyResult result;

  assert(run_placed_companion_case(3500000, true, &result) ==
         PART_COMPANION_VERIFY_FAIL);

  assert(result.missing_requirement_count == 1u);
  assert(result.placement_pending_count == 0u);
  assert(result.placement_verified);
  assert(!result.passed);
}

static void test_companion_unplaced_footprint_remains_unverified(void) {
  PartCompanionVerifyResult result;

  assert(run_placed_companion_case(2500000, false, &result) ==
         PART_COMPANION_VERIFY_UNVERIFIED);

  assert(result.unverified_requirement_count == 1u);
  assert(!result.placement_verified);
  assert(result.placement_pending_count == 0u);
}

static void test_companion_verified_candidate_with_pending_placement(void) {
  PartCompanionVerifyResult result;
  bool connectivity = false;
  PartSource source = verified_source();
  assert(run_companion_case(true, false, source, source, &result,
                            &connectivity) == PART_COMPANION_VERIFY_UNVERIFIED);
  assert(connectivity);
  assert(result.satisfied_requirement_count == 1u);
  assert(result.placement_pending_count == 1u);
  assert(!result.placement_verified);
}

static void test_companion_missing_candidate_fails(void) {
  PartCompanionVerifyResult result;
  bool connectivity = true;
  PartSource source = verified_source();
  assert(run_companion_case(false, false, source, source, &result,
                            &connectivity) == PART_COMPANION_VERIFY_FAIL);
  assert(!connectivity);
  assert(result.missing_requirement_count == 1u);
}

static void test_companion_return_net_mismatch_fails(void) {
  PartCompanionVerifyResult result;
  bool connectivity = true;
  PartSource source = verified_source();
  assert(run_companion_case(true, true, source, source, &result,
                            &connectivity) == PART_COMPANION_VERIFY_FAIL);
  assert(!connectivity);
  assert(result.missing_requirement_count == 1u);
}

static void test_companion_unverified_candidate_rating_is_unverified(void) {
  PartCompanionVerifyResult result;
  bool connectivity = true;
  PartSource candidate_source;
  memset(&candidate_source, 0, sizeof(candidate_source));
  candidate_source.url = "https://example.invalid/unknown.pdf";
  candidate_source.document = "Unverified Datasheet";
  candidate_source.status = PART_SOURCE_UNVERIFIED;
  PartSource requirement_source = verified_source();
  assert(run_companion_case(true, false, candidate_source, requirement_source,
                            &result,
                            &connectivity) == PART_COMPANION_VERIFY_UNVERIFIED);
  assert(!connectivity);
  assert(result.unverified_requirement_count > 0u);
}

static void test_companion_requirement_source_unverified(void) {
  PartCompanionVerifyResult result;
  bool connectivity = true;
  PartSource candidate_source = verified_source();
  PartSource requirement_source;
  memset(&requirement_source, 0, sizeof(requirement_source));
  requirement_source.url = "https://example.invalid/req.pdf";
  requirement_source.document = "Unverified Requirement Source";
  requirement_source.status = PART_SOURCE_UNVERIFIED;
  assert(run_companion_case(true, false, candidate_source, requirement_source,
                            &result,
                            &connectivity) == PART_COMPANION_VERIFY_UNVERIFIED);
  assert(!connectivity);
}

static void test_catalogue_companion_metadata_provenance(void) {
  static const char text[] =
      "(copper_parts (schema 2)"
      " (part (id regulator_r2_test) (kind U)"
      "  (identity_source (url \"https://example.invalid/product\")"
      "    (document \"Product page\") (status verified)"
      "    (verified_by \"reviewer\") (verified_on \"2026-11-26\"))"
      "  (pins (pin VIN 1 1) (pin GND 2 2))"
      "  (companions"
      "   (requirement (id input_cap) (kind C) (rating capacitance)"
      "    (minimum_value 1000000) (unit pF)"
      "    (anchor_symbol_pin 1) (companion_symbol_pin 1)"
      "    (return_anchor_symbol_pin 2) (return_companion_symbol_pin 2)"
      "    (minimum_count 1) (max_distance_nm 3000000)"
      "    (net_relation same_net)"
      "    (source (url \"https://example.invalid/reg.pdf\")"
      "      (document \"Regulator datasheet\") (revision \"Rev A\")"
      "      (page 8) (status verified)"
      "      (verified_by \"reviewer\") (verified_on \"2026-11-26\"))))"
      "  (companion_metadata (status complete_verified)"
      "    (source (url \"https://example.invalid/reg.pdf\")"
      "      (document \"Regulator datasheet\") (revision \"Rev A\")"
      "      (page 9) (status verified)"
      "      (verified_by \"reviewer\") (verified_on \"2026-11-26\")))))";
  Arena arena;
  PartCatalogue catalogue;
  PartCatalogueError error;
  arena_init(&arena, 8192u);
  PartCatalogueStatus status =
      part_catalogue_parse(&arena, text, sizeof(text) - 1u, &catalogue, &error);
  if (status != PART_CATALOGUE_OK) {
    fprintf(stderr,
            "companion catalogue parse failed: %s field=%s message=%s\n",
            part_catalogue_status_name(status), error.field ? error.field : "-",
            error.message ? error.message : "-");
  }
  assert(status == PART_CATALOGUE_OK);
  assert(catalogue.part_count == 1u);
  const PartRecord *part = &catalogue.parts[0];
  assert(part->companion_requirement_count == 1u);
  assert(part->companion_requirements[0].minimum_value == 1000000);
  assert(part->companion_metadata_source.status == PART_SOURCE_VERIFIED);
  assert(part_record_companion_requirements_verified(part));
  assert(part_record_sources_verified(part));
  arena_destroy(&arena);

  /* Legacy status-only spelling remains readable, but has no evidence for
   * the completeness claim and therefore cannot pass the companion gate. */
  static const char legacy[] = "(copper_parts (schema 2)"
                               " (part (id legacy_meta) (kind U)"
                               "  (companion_metadata complete_verified)))";
  arena_init(&arena, 4096u);
  assert(part_catalogue_parse(&arena, legacy, sizeof(legacy) - 1u, &catalogue,
                              &error) == PART_CATALOGUE_OK);
  assert(!part_record_companion_requirements_verified(&catalogue.parts[0]));
  arena_destroy(&arena);

  /* An empty list can be verified only when the completeness claim itself
   * has explicit provenance. */
  static const char empty_verified[] =
      "(copper_parts (schema 2)"
      " (part (id no_companions) (kind U)"
      "  (companion_metadata (status complete_verified)"
      "   (source (url \"https://example.invalid/no-companions\")"
      "    (document \"Product Datasheet\") (status verified)"
      "    (verified_by \"reviewer\")"
      "    (verified_on \"2026-11-26\")))))";
  arena_init(&arena, 4096u);
  assert(part_catalogue_parse(&arena, empty_verified,
                              sizeof(empty_verified) - 1u, &catalogue,
                              &error) == PART_CATALOGUE_OK);
  assert(catalogue.parts[0].companion_requirement_count == 0u);
  assert(part_record_companion_requirements_verified(&catalogue.parts[0]));
  arena_destroy(&arena);
}

static void test_companion_null_connection_storage_rejected(void) {
  Arena arena;
  CopperDesignIntent intent;
  CopperIntentResolution resolution;
  PartCompanionVerifyResult result;
  memset(&intent, 0, sizeof(intent));
  memset(&resolution, 0, sizeof(resolution));
  memset(&result, 0, sizeof(result));
  intent.connection_count = 1u;
  intent.connections = NULL;
  arena_init(&arena, 4096u);
  assert(part_companion_verify(&arena, &intent, &resolution, &result) ==
         PART_COMPANION_VERIFY_ERR_ARGUMENT);
  arena_destroy(&arena);
}

int main(void) {
  test_netlist_output_output_conflict();
  test_netlist_input_without_driver();
  test_netlist_output_to_input_passes();
  test_open_collector_is_not_guaranteed_driver();
  test_unknown_electrical_type_is_unverified();
  test_missing_footprint_pad_mapping_fails();
  test_single_terminal_net_policy_warns();
  test_external_power_source_confirmation_and_binding();
  test_no_connect_electrical_type_cannot_be_net_connected();
  test_netlist_pin_pair_regression_matrix();
  test_external_source_intent_confirmation_api();
  test_companion_verified_candidate_with_pending_placement();
  test_companion_placed_within_max_distance_passes();
  test_companion_placed_beyond_max_distance_fails();
  test_companion_unplaced_footprint_remains_unverified();
  test_companion_missing_candidate_fails();
  test_companion_return_net_mismatch_fails();
  test_companion_unverified_candidate_rating_is_unverified();
  test_companion_requirement_source_unverified();
  test_catalogue_companion_metadata_provenance();
  test_companion_null_connection_storage_rejected();
  puts("Copper R2 verification tests passed.");
  return 0;
}
