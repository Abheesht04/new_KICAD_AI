#ifdef NDEBUG
#undef NDEBUG
#endif
#include "circuit_synthesis.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static CopperCircuitEvidence user_evidence(const char *field,
                                           const char *value) {
  CopperCircuitEvidence evidence;
  memset(&evidence, 0, sizeof(evidence));
  evidence.kind = COPPER_PIN_EVIDENCE_USER_ENTRY;
  evidence.source_field = field;
  evidence.raw_value = value;
  return evidence;
}

static void test_generic_two_component_graph(void) {
  Arena arena;
  arena_init(&arena, 4096u);

  KicadSymbolPin resistor_pins[] = {
      {.number = "1", .name = "A", .electrical_type = "passive", .unit = 1u, .body_style = 1u},
      {.number = "2", .name = "B", .electrical_type = "passive", .unit = 1u, .body_style = 1u},
  };
  KicadSymbolPin connector_pins[] = {
      {.number = "1", .name = "SIGNAL", .electrical_type = "passive", .unit = 1u, .body_style = 1u},
      {.number = "2", .name = "RETURN", .electrical_type = "passive", .unit = 1u, .body_style = 1u},
  };

  PartPinMap resistor_maps[] = {
      {.terminal = "A", .symbol_pin = "1", .footprint_pad = "1", .has_symbol_unit = true, .symbol_unit = 1u, .has_body_style = true, .body_style = 1u},
      {.terminal = "B", .symbol_pin = "2", .footprint_pad = "2", .has_symbol_unit = true, .symbol_unit = 1u, .has_body_style = true, .body_style = 1u},
  };
  PartRecord resistor_part;
  memset(&resistor_part, 0, sizeof(resistor_part));
  resistor_part.pins = resistor_maps;
  resistor_part.pin_count = 2u;

  CopperCircuitComponentBinding components[] = {
      {.reference = "R1", .part = &resistor_part,
       .effective_symbol_pins = resistor_pins,
       .effective_symbol_pin_count = 2u,
       .symbol_pin_inventory_complete = true,
       .function_id = "passive.resistor",
       .functional_role = "divider.upper"},
      {.reference = "J1", .part = NULL,
       .effective_symbol_pins = connector_pins,
       .effective_symbol_pin_count = 2u,
       .symbol_pin_inventory_complete = true,
       .function_id = "passive.connector",
       .functional_role = "external.interface"},
  };

  CopperCircuitSameNetConstraint same_net = {
      .endpoint_a = {.reference = "R1", .logical_terminal = "B"},
      .endpoint_b = {.reference = "J1", .symbol_pin = "1"},
      .net_name = "SIGNAL_OUT",
      .purpose = "signal",
      .evidence = user_evidence("functional_relation", "R1.B == J1.1"),
      .description = "generic resistor-to-connector signal relationship",
  };

  CopperCircuitNoConnectConstraint no_connects[] = {
      {.endpoint = {.reference = "R1", .symbol_pin = "1"},
       .evidence = user_evidence("no_connect", "R1.1 explicitly unused")},
      {.endpoint = {.reference = "J1", .symbol_pin = "2"},
       .evidence = user_evidence("no_connect", "J1.2 explicitly unused")},
  };

  CopperCircuitFunctionalGraph graph = {
      .version = COPPER_CIRCUIT_SYNTHESIS_VERSION,
      .components = components,
      .component_count = 2u,
      .same_net_constraints = &same_net,
      .same_net_constraint_count = 1u,
      .no_connect_constraints = no_connects,
      .no_connect_constraint_count = 2u,
      .sources_unchanged = true,
  };

  CopperCircuitSynthesisOptions options = {
      .generated_net_prefix = "N",
      .reject_single_endpoint_nets = false,
  };
  CopperCircuitSynthesisResult result;
  CopperCircuitSynthesisStatus status = copper_circuit_synthesize(
      &arena, &graph, &options, &result);

  assert(status == COPPER_CIRCUIT_SYNTHESIS_OK);
  assert(result.connectivity_complete);
  assert(result.constraints_read == 1u);
  assert(result.constraints_resolved == 1u);
  assert(result.no_connects_resolved == 2u);
  assert(result.net_count == 1u);
  assert(result.proposal_count == 4u);
  assert(result.unassigned_pin_count == 0u);

  size_t assignments = 0u;
  size_t ncs = 0u;
  for (size_t i = 0; i < result.proposal_count; ++i) {
    assert(result.proposals[i].review_state == COPPER_PIN_REVIEW_PENDING);
    if (result.proposals[i].kind == COPPER_NET_PROPOSAL_ASSIGN_NET) {
      ++assignments;
      assert(strcmp(result.proposals[i].net_name, "SIGNAL_OUT") == 0);
      assert(strcmp(result.proposals[i].purpose, "signal") == 0);
    } else {
      ++ncs;
      assert(result.proposals[i].net_name == NULL);
    }
    assert(result.proposals[i].evidence_count > 0u);
  }
  assert(assignments == 2u && ncs == 2u);

  CopperPinReviewBundle bundle;
  memset(&bundle, 0, sizeof(bundle));
  assert(copper_circuit_synthesis_attach_review_bundle(&result, &bundle));
  assert(bundle.net_proposals == result.proposals);
  assert(bundle.net_proposal_count == result.proposal_count);
  assert(bundle.source_files_unchanged);
  assert(!bundle.all_proposals_reviewed);

  CopperNetProposal sentinel;
  memset(&sentinel, 0, sizeof(sentinel));
  CopperPinReviewBundle occupied = {
      .net_proposals = &sentinel,
      .net_proposal_count = 1u,
      .source_files_unchanged = true,
  };
  assert(!copper_circuit_synthesis_attach_review_bundle(&result, &occupied));

  arena_destroy(&arena);
}

static void test_unassigned_pin_is_partial(void) {
  Arena arena;
  arena_init(&arena, 4096u);

  KicadSymbolPin pins[] = {
      {.number = "1", .name = "A", .electrical_type = "passive", .unit = 1u, .body_style = 1u},
      {.number = "2", .name = "B", .electrical_type = "passive", .unit = 1u, .body_style = 1u},
  };
  CopperCircuitComponentBinding component = {
      .reference = "R1",
      .effective_symbol_pins = pins,
      .effective_symbol_pin_count = 2u,
      .symbol_pin_inventory_complete = true,
  };
  CopperCircuitNoConnectConstraint nc = {
      .endpoint = {.reference = "R1", .symbol_pin = "1"},
      .evidence = user_evidence("no_connect", "explicit NC"),
  };
  CopperCircuitFunctionalGraph graph = {
      .version = COPPER_CIRCUIT_SYNTHESIS_VERSION,
      .components = &component,
      .component_count = 1u,
      .no_connect_constraints = &nc,
      .no_connect_constraint_count = 1u,
      .sources_unchanged = true,
  };
  CopperCircuitSynthesisResult result;
  CopperCircuitSynthesisStatus status =
      copper_circuit_synthesize(&arena, &graph, NULL, &result);

  assert(status == COPPER_CIRCUIT_SYNTHESIS_PARTIAL);
  assert(!result.pin_coverage_complete);
  assert(!result.connectivity_complete);
  assert(result.unassigned_pin_count == 1u);
  assert(result.proposal_count == 1u);
  assert(result.proposals[0].kind == COPPER_NET_PROPOSAL_NO_CONNECT);

  arena_destroy(&arena);
}

static void test_conflicting_net_names_are_withheld(void) {
  Arena arena;
  arena_init(&arena, 4096u);

  KicadSymbolPin pins[] = {
      {.number = "1", .name = "A", .electrical_type = "passive", .unit = 1u, .body_style = 1u},
      {.number = "2", .name = "B", .electrical_type = "passive", .unit = 1u, .body_style = 1u},
  };
  CopperCircuitComponentBinding components[] = {
      {.reference = "R1", .effective_symbol_pins = pins,
       .effective_symbol_pin_count = 2u, .symbol_pin_inventory_complete = true},
      {.reference = "R2", .effective_symbol_pins = pins,
       .effective_symbol_pin_count = 2u, .symbol_pin_inventory_complete = true},
  };
  CopperCircuitSameNetConstraint constraints[] = {
      {.endpoint_a = {.reference = "R1", .symbol_pin = "1"},
       .endpoint_b = {.reference = "R2", .symbol_pin = "1"},
       .net_name = "NET_A",
       .evidence = user_evidence("relation", "relation A")},
      {.endpoint_a = {.reference = "R1", .symbol_pin = "1"},
       .endpoint_b = {.reference = "R2", .symbol_pin = "1"},
       .net_name = "NET_B",
       .evidence = user_evidence("relation", "relation B")},
  };
  CopperCircuitFunctionalGraph graph = {
      .version = COPPER_CIRCUIT_SYNTHESIS_VERSION,
      .components = components,
      .component_count = 2u,
      .same_net_constraints = constraints,
      .same_net_constraint_count = 2u,
      .sources_unchanged = true,
  };
  CopperCircuitSynthesisResult result;
  CopperCircuitSynthesisStatus status =
      copper_circuit_synthesize(&arena, &graph, NULL, &result);

  assert(status == COPPER_CIRCUIT_SYNTHESIS_PARTIAL);
  assert(result.constraints_resolved == 2u);
  assert(result.net_count == 1u);
  assert(result.nets[0].conflicted);
  assert(result.proposal_count == 0u);
  assert(result.issue_count > 0u);

  arena_destroy(&arena);
}

int main(void) {
  test_generic_two_component_graph();
  test_unassigned_pin_is_partial();
  test_conflicting_net_names_are_withheld();
  puts("circuit synthesis tests: PASS");
  return 0;
}
