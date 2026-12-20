#ifdef NDEBUG
#undef NDEBUG
#endif

#include "engineering_loop.h"
#include "pcb_post_layout.h"
#include "engineering_loop_json.h"
#include "json_extractor.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void init_pad(BoardPad *pad, uint32_t footprint, const char *number,
                     G2Point position, uint32_t net) {
  memset(pad, 0, sizeof(*pad));
  pad->footprint = footprint;
  pad->number = number;
  pad->type = BOARD_PAD_SMD;
  pad->shape = BOARD_PAD_RECT;
  pad->pos = position;
  pad->size = (G2Point){600000, 600000};
  pad->layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  pad->net = net;
  pad->rotation_exact = true;
}

static void test_simple_dc_board_runs_post_layout_mna(void) {
  Arena arena;
  arena_init(&arena, 256u * 1024u);

  PartPinMap source_pin_maps[2];
  memset(source_pin_maps, 0, sizeof(source_pin_maps));
  source_pin_maps[0].terminal = "positive";
  source_pin_maps[0].symbol_pin = "1";
  source_pin_maps[0].footprint_pad = "1";
  source_pin_maps[1].terminal = "negative";
  source_pin_maps[1].symbol_pin = "2";
  source_pin_maps[1].footprint_pad = "2";

  PartPinMap resistor_pin_maps[2];
  memset(resistor_pin_maps, 0, sizeof(resistor_pin_maps));
  resistor_pin_maps[0].terminal = "1";
  resistor_pin_maps[0].symbol_pin = "1";
  resistor_pin_maps[0].footprint_pad = "1";
  resistor_pin_maps[1].terminal = "2";
  resistor_pin_maps[1].symbol_pin = "2";
  resistor_pin_maps[1].footprint_pad = "2";

  PartRecord source_part;
  memset(&source_part, 0, sizeof(source_part));
  source_part.id = "test_dc_source_connector";
  source_part.kind = PART_KIND_CONNECTOR;
  source_part.symbol_id = "Connector_Generic:Conn_01x02";
  source_part.footprint_id = "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical";
  source_part.pins = source_pin_maps;
  source_part.pin_count = 2u;

  PartRecord resistor_part;
  memset(&resistor_part, 0, sizeof(resistor_part));
  resistor_part.id = "test_resistor_1k";
  resistor_part.kind = PART_KIND_RESISTOR;
  resistor_part.symbol_id = "Device:R";
  resistor_part.footprint_id = "Resistor_SMD:R_0603_1608Metric";
  resistor_part.pins = resistor_pin_maps;
  resistor_part.pin_count = 2u;

  EngineeringComponentBinding bindings[2];
  memset(bindings, 0, sizeof(bindings));
  bindings[0].reference = "V1";
  bindings[0].part = &source_part;
  bindings[0].pin_count = 2u;
  bindings[0].pin_numbers[0] = "1";
  bindings[0].pin_numbers[1] = "2";
  bindings[0].has_element_template = true;
  bindings[0].element_template.kind = CIRCUIT_VOLTAGE_SOURCE;
  bindings[0].element_template.value_si = 5.0;
  bindings[0].element_template.has_dc_value = true;
  bindings[1].reference = "R1";
  bindings[1].part = &resistor_part;
  bindings[1].pin_count = 2u;
  bindings[1].pin_numbers[0] = "1";
  bindings[1].pin_numbers[1] = "2";
  bindings[1].has_value_override = true;
  bindings[1].value_override_si = 1000.0;

  CopperTopology topology;
  assert(copper_topology_init(&arena, 2u, 4u, 2u, 4u, &topology) ==
         COPPER_TOPOLOGY_OK);
  CopperTopologyComponentSpec v1_spec = {
      "uuid-v1", "V1", "5V", source_part.id,
      source_part.symbol_id, source_part.footprint_id};
  CopperTopologyPinSpec v1_pins[2] = {
      {"1", "positive", "power_in", "1", false, 0u, false, 0u, NULL},
      {"2", "negative", "ground", "2", false, 0u, false, 0u, NULL}};
  CopperTopologyComponentSpec r1_spec = {
      "uuid-r1", "R1", "1k", resistor_part.id,
      resistor_part.symbol_id, resistor_part.footprint_id};
  CopperTopologyPinSpec r1_pins[2] = {
      {"1", "1", "passive", "1", false, 0u, false, 0u, NULL},
      {"2", "2", "passive", "2", false, 0u, false, 0u, NULL}};
  assert(copper_topology_add_component(&topology, &v1_spec, v1_pins, 2u,
                                       NULL) == COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_component(&topology, &r1_spec, r1_pins, 2u,
                                       NULL) == COPPER_TOPOLOGY_OK);
  CopperTopologyNetSpec vin_spec = {"1", "VIN", "Power"};
  CopperTopologyNetSpec gnd_spec = {"2", "GND", "Power"};
  size_t vin_index = SIZE_MAX, gnd_index = SIZE_MAX;
  assert(copper_topology_add_net(&topology, &vin_spec, &vin_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_net(&topology, &gnd_spec, &gnd_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "V1", "1", vin_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "V1", "2", gnd_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "R1", "1", vin_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "R1", "2", gnd_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_OK);

  BoardNet nets[2] = {{1u, "VIN"}, {2u, "GND"}};
  BoardFootprint footprints[2];
  memset(footprints, 0, sizeof(footprints));
  footprints[0].reference = "V1";
  footprints[0].first_pad = 0u;
  footprints[0].pad_count = 2u;
  footprints[1].reference = "R1";
  footprints[1].first_pad = 2u;
  footprints[1].pad_count = 2u;
  BoardPad pads[4];
  init_pad(&pads[0], 0u, "1", (G2Point){0, 0}, 1u);
  init_pad(&pads[1], 0u, "2", (G2Point){0, 1000000}, 2u);
  init_pad(&pads[2], 1u, "1", (G2Point){10000000, 0}, 1u);
  init_pad(&pads[3], 1u, "2", (G2Point){10000000, 1000000}, 2u);
  BoardTrack tracks[2];
  memset(tracks, 0, sizeof(tracks));
  tracks[0].a = pads[0].pos;
  tracks[0].b = pads[2].pos;
  tracks[0].width = 250000;
  tracks[0].layer = BOARD_LAYER_F_CU;
  tracks[0].net = 1u;
  tracks[1].a = pads[1].pos;
  tracks[1].b = pads[3].pos;
  tracks[1].width = 250000;
  tracks[1].layer = BOARD_LAYER_F_CU;
  tracks[1].net = 2u;
  BoardLayerInfo layer = {0u, BOARD_LAYER_F_CU, BOARD_LAYER_TYPE_SIGNAL, NULL};
  Board board;
  memset(&board, 0, sizeof(board));
  board.layers = &layer;
  board.layer_count = 1u;
  board.nets = nets;
  board.net_count = 2u;
  board.footprints = footprints;
  board.footprint_count = 2u;
  board.pads = pads;
  board.pad_count = 4u;
  board.tracks = tracks;
  board.track_count = 2u;
  board.rules.copper_layers = 1u;

  EngineeringLoopOptions options = engineering_loop_default_options();
  options.run_post_layout_mna = true;
  options.post_layout_options.physics.copper_thickness_nm_by_layer[
      BOARD_LAYER_F_CU] = 35000;
  options.post_layout_options.max_contacts = 128u;
  options.post_layout_options.max_nodes = 64u;
  options.post_layout_options.max_branches = 64u;
  BoardDiag board_diag;
  memset(&board_diag, 0, sizeof(board_diag));
  EngineeringLoopResult result;
  assert(engineering_loop_run(&arena, &topology, bindings, 2u, &board,
                              &board_diag, NULL, &options, &result) ==
         ENGINEERING_LOOP_OK);
  assert(result.circuit_built);
  assert(result.simulation_converged);
  assert(result.post_layout_attempted);
  assert(result.post_layout.status == COPPER_PCB_POST_LAYOUT_OK);
  assert(result.post_layout.converged);
  assert(result.post_layout.electrical_analysis.attempted);
  assert(result.post_layout.electrical_analysis.mode ==
         COPPER_ELECTRICAL_ANALYSIS_DC_OPERATING_POINT);
  assert(result.post_layout.electrical_analysis.status ==
         COPPER_ELECTRICAL_ANALYSIS_OK);
  assert(result.post_layout.electrical_analysis.solver_status == MNA_OK);
  assert(result.post_layout.used_upper_resistance_bounds);
  assert(result.post_layout.simulated_branch_count == 2u);
  assert(result.post_layout.terminal_count == 4u);
  assert(result.post_layout.total_copper_loss_w > 0.0);
  assert(result.post_layout.maximum_terminal_voltage_delta_v > 0.0);
  assert(result.post_layout.maximum_terminal_voltage_delta_v < 0.001);
  assert(result.post_layout.circuit.element_count == 4u);
  assert(result.post_layout.operating_point.converged);

  size_t json_length = 0u;
  char *json = engineering_loop_json_to_string(&topology, &result, &json_length);
  assert(json != NULL && json_length > 0u);
  Arena json_arena;
  arena_init(&json_arena, 64u * 1024u);
  CopperJsonDocument document;
  CopperJsonError json_error;
  assert(copper_json_parse(&json_arena, json, json_length, &document,
                           &json_error) == COPPER_JSON_OK);
  size_t physical_token = copper_json_object_get(
      &document, document.root, "physical");
  assert(physical_token != COPPER_JSON_NO_TOKEN);
  size_t post_layout_token = copper_json_object_get(
      &document, physical_token, "post_layout_mna");
  assert(post_layout_token != COPPER_JSON_NO_TOKEN);
  size_t status_token = copper_json_object_get(
      &document, post_layout_token, "status");
  const char *status_text = NULL;
  assert(copper_json_token_string(&document, status_token, &json_arena,
                                  &status_text));
  assert(strcmp(status_text, "OK") == 0);
  free(json);
  arena_destroy(&json_arena);
  /* Same arbitrary circuit, but no copper. The coupled search must actually
     produce conductors and evaluate the extracted DC network. */
  Board placed=board;
  BoardLayerInfo layers[2]={{0u,BOARD_LAYER_F_CU,BOARD_LAYER_TYPE_SIGNAL,NULL},{31u,BOARD_LAYER_B_CU,BOARD_LAYER_TYPE_SIGNAL,NULL}};
  BoardEdge edge={0};edge.kind=BOARD_EDGE_RECT;edge.p0=(G2Point){-2000000,-2000000};edge.p1=(G2Point){12000000,3000000};
  placed.edges=&edge;placed.edge_count=1;placed.layers=layers;placed.layer_count=2;placed.rules.copper_layers=2;placed.rules.board_thickness=1600000;
  placed.tracks=NULL;placed.track_count=0;
  FabRule rule={0};rule.id="test_width";rule.kind="min_track_width";rule.value=250000;rule.severity=FAB_SEV_REQUIRED;
  FabRuleSet rules={0};rules.rules=&rule;rules.rule_count=1;
  options.run_dfm=true;options.dfm_options.copper_oz_x10=10;options.dfm_options.edge_type="routed";options.dfm_options.mask_color="standard";
  options.run_route_closure=true;options.closure_passes=5;options.closure_max_voltage_delta_v=0.01;options.closure_max_loss_w=0.01;
  options.router_options.trace_width_nm=200000;options.router_options.clearance_nm=100000;
  options.closure_router.layer=BOARD_LAYER_F_CU;options.closure_router.two_layer=true;options.closure_router.grid_pitch_nm=125000;
  options.closure_router.edge_clearance_nm=125000;options.closure_router.max_cells_per_route=50000;options.closure_router.max_total_expanded_nodes=100000;
  options.closure_router.max_total_route_segments=512;options.closure_router.via_size_nm=600000;options.closure_router.via_drill_nm=300000;
  options.post_layout_options.physics.copper_thickness_nm_by_layer[BOARD_LAYER_F_CU]=35000;
  options.post_layout_options.physics.copper_thickness_nm_by_layer[BOARD_LAYER_B_CU]=35000;
  options.post_layout_options.physics.barrel_plating_thickness_nm=25000;
  EngineeringLoopResult coupled;
  assert(engineering_loop_run(&arena,&topology,bindings,2,&placed,NULL,&rules,&options,&coupled)==ENGINEERING_LOOP_OK);
  assert(coupled.closure_attempted&&coupled.closure_selected&&coupled.closure.trial_count==5);
  assert(placed.track_count==0&&coupled.closure.board.track_count>=2);
  assert(coupled.post_layout.status==COPPER_PCB_POST_LAYOUT_OK&&coupled.post_layout.total_copper_loss_w>0);
  assert(coupled.closure.trials[coupled.closure.selected].eligible&&!coupled.design_ready);
  bool saw_electrical_width_finding = false;
  for (size_t i = 0; i < coupled.finding_count; ++i) {
    if (coupled.findings[i].code &&
        strcmp(coupled.findings[i].code, "ROUTE_WIDTH_ELECTRICALLY_SIZED") == 0) {
      saw_electrical_width_finding = true;
      assert(coupled.findings[i].has_measurement);
      assert(coupled.findings[i].measured >= 250000.0);
    }
  }
  assert(saw_electrical_width_finding);
  for(size_t i=0;i<coupled.closure.board.track_count;++i)assert(coupled.closure.board.tracks[i].width>=250000);
  printf("Coupled fixture: trials=%zu selected=%zu copper_loss=%.9g Vdelta=%.9g tracks=%zu\n",coupled.closure.trial_count,coupled.closure.selected,coupled.post_layout.total_copper_loss_w,coupled.post_layout.maximum_terminal_voltage_delta_v,coupled.closure.board.track_count);
  options.closure_max_voltage_delta_v=1e-12;options.closure_passes=2;
  EngineeringLoopResult rejected;
  assert(engineering_loop_run(&arena,&topology,bindings,2,&placed,NULL,&rules,&options,&rejected)==ENGINEERING_LOOP_OK);
  assert(rejected.closure_attempted&&!rejected.closure_selected&&placed.track_count==0);
  arena_destroy(&arena);
}


static void init_thru_pad(BoardPad *pad, uint32_t footprint,
                          const char *number, G2Point position, uint32_t net) {
  init_pad(pad, footprint, number, position, net);
  pad->type = BOARD_PAD_THRU;
  pad->layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU) |
                BOARD_LAYER_BIT(BOARD_LAYER_B_CU);
  pad->drill = (G2Point){700000, 700000};
}

static void test_two_layer_through_hole_board_runs_post_layout_mna(void) {
  Arena arena;
  arena_init(&arena, 256u * 1024u);

  PartPinMap source_pin_maps[2];
  memset(source_pin_maps, 0, sizeof(source_pin_maps));
  source_pin_maps[0].terminal = "positive";
  source_pin_maps[0].symbol_pin = "1";
  source_pin_maps[0].footprint_pad = "1";
  source_pin_maps[1].terminal = "negative";
  source_pin_maps[1].symbol_pin = "2";
  source_pin_maps[1].footprint_pad = "2";

  PartPinMap resistor_pin_maps[2];
  memset(resistor_pin_maps, 0, sizeof(resistor_pin_maps));
  resistor_pin_maps[0].terminal = "1";
  resistor_pin_maps[0].symbol_pin = "1";
  resistor_pin_maps[0].footprint_pad = "1";
  resistor_pin_maps[1].terminal = "2";
  resistor_pin_maps[1].symbol_pin = "2";
  resistor_pin_maps[1].footprint_pad = "2";

  PartRecord source_part;
  memset(&source_part, 0, sizeof(source_part));
  source_part.id = "test_dc_source_pth_connector";
  source_part.kind = PART_KIND_CONNECTOR;
  source_part.symbol_id = "Connector_Generic:Conn_01x02";
  source_part.footprint_id = "TerminalBlock:Test_2P";
  source_part.pins = source_pin_maps;
  source_part.pin_count = 2u;

  PartRecord resistor_part;
  memset(&resistor_part, 0, sizeof(resistor_part));
  resistor_part.id = "test_pth_resistor_1k";
  resistor_part.kind = PART_KIND_RESISTOR;
  resistor_part.symbol_id = "Device:R";
  resistor_part.footprint_id = "Resistor_THT:Test";
  resistor_part.pins = resistor_pin_maps;
  resistor_part.pin_count = 2u;

  EngineeringComponentBinding bindings[2];
  memset(bindings, 0, sizeof(bindings));
  bindings[0].reference = "J1";
  bindings[0].part = &source_part;
  bindings[0].pin_count = 2u;
  bindings[0].pin_numbers[0] = "1";
  bindings[0].pin_numbers[1] = "2";
  bindings[0].has_element_template = true;
  bindings[0].element_template.kind = CIRCUIT_VOLTAGE_SOURCE;
  bindings[0].element_template.value_si = 5.0;
  bindings[0].element_template.has_dc_value = true;
  bindings[1].reference = "R1";
  bindings[1].part = &resistor_part;
  bindings[1].pin_count = 2u;
  bindings[1].pin_numbers[0] = "1";
  bindings[1].pin_numbers[1] = "2";
  bindings[1].has_value_override = true;
  bindings[1].value_override_si = 1000.0;

  CopperTopology topology;
  assert(copper_topology_init(&arena, 2u, 4u, 2u, 4u, &topology) ==
         COPPER_TOPOLOGY_OK);
  CopperTopologyComponentSpec j1_spec = {
      "uuid-j1", "J1", "5V", source_part.id,
      source_part.symbol_id, source_part.footprint_id};
  CopperTopologyPinSpec j1_pins[2] = {
      {"1", "positive", "power_in", "1", false, 0u, false, 0u, NULL},
      {"2", "negative", "ground", "2", false, 0u, false, 0u, NULL}};
  CopperTopologyComponentSpec r1_spec = {
      "uuid-r1", "R1", "1k", resistor_part.id,
      resistor_part.symbol_id, resistor_part.footprint_id};
  CopperTopologyPinSpec r1_pins[2] = {
      {"1", "1", "passive", "1", false, 0u, false, 0u, NULL},
      {"2", "2", "passive", "2", false, 0u, false, 0u, NULL}};
  assert(copper_topology_add_component(&topology, &j1_spec, j1_pins, 2u,
                                       NULL) == COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_component(&topology, &r1_spec, r1_pins, 2u,
                                       NULL) == COPPER_TOPOLOGY_OK);
  CopperTopologyNetSpec vin_spec = {"1", "VIN", "Power"};
  CopperTopologyNetSpec gnd_spec = {"2", "GND", "Power"};
  size_t vin_index = SIZE_MAX, gnd_index = SIZE_MAX;
  assert(copper_topology_add_net(&topology, &vin_spec, &vin_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_add_net(&topology, &gnd_spec, &gnd_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "J1", "1", vin_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "J1", "2", gnd_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "R1", "1", vin_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_connect(&topology, "R1", "2", gnd_index) ==
         COPPER_TOPOLOGY_OK);
  assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_OK);

  BoardNet nets[2] = {{1u, "VIN"}, {2u, "GND"}};
  BoardFootprint footprints[2];
  memset(footprints, 0, sizeof(footprints));
  footprints[0].reference = "J1";
  footprints[0].first_pad = 0u;
  footprints[0].pad_count = 2u;
  footprints[1].reference = "R1";
  footprints[1].first_pad = 2u;
  footprints[1].pad_count = 2u;
  BoardPad pads[4];
  init_thru_pad(&pads[0], 0u, "1", (G2Point){0, 0}, 1u);
  init_thru_pad(&pads[1], 0u, "2", (G2Point){0, 1000000}, 2u);
  init_thru_pad(&pads[2], 1u, "1", (G2Point){10000000, 0}, 1u);
  init_thru_pad(&pads[3], 1u, "2", (G2Point){10000000, 1000000}, 2u);
  BoardTrack tracks[2];
  memset(tracks, 0, sizeof(tracks));
  tracks[0].a = pads[0].pos;
  tracks[0].b = pads[2].pos;
  tracks[0].width = 250000;
  tracks[0].layer = BOARD_LAYER_F_CU;
  tracks[0].net = 1u;
  tracks[1].a = pads[1].pos;
  tracks[1].b = pads[3].pos;
  tracks[1].width = 250000;
  tracks[1].layer = BOARD_LAYER_F_CU;
  tracks[1].net = 2u;
  BoardLayerInfo layers[2] = {
      {0u, BOARD_LAYER_F_CU, BOARD_LAYER_TYPE_SIGNAL, NULL},
      {31u, BOARD_LAYER_B_CU, BOARD_LAYER_TYPE_SIGNAL, NULL}};
  Board board;
  memset(&board, 0, sizeof(board));
  board.layers = layers;
  board.layer_count = 2u;
  board.nets = nets;
  board.net_count = 2u;
  board.footprints = footprints;
  board.footprint_count = 2u;
  board.pads = pads;
  board.pad_count = 4u;
  board.tracks = tracks;
  board.track_count = 2u;
  board.rules.copper_layers = 2u;
  board.rules.board_thickness = 1600000;

  EngineeringLoopOptions options = engineering_loop_default_options();
  options.run_post_layout_mna = true;
  options.post_layout_options.physics.copper_thickness_nm_by_layer[
      BOARD_LAYER_F_CU] = 35000;
  options.post_layout_options.physics.copper_thickness_nm_by_layer[
      BOARD_LAYER_B_CU] = 35000;
  options.post_layout_options.physics.barrel_plating_thickness_nm = 20000;
  options.post_layout_options.max_contacts = 128u;
  options.post_layout_options.max_nodes = 64u;
  options.post_layout_options.max_branches = 64u;
  BoardDiag board_diag;
  memset(&board_diag, 0, sizeof(board_diag));
  EngineeringLoopResult result;
  assert(engineering_loop_run(&arena, &topology, bindings, 2u, &board,
                              &board_diag, NULL, &options, &result) ==
         ENGINEERING_LOOP_OK);
  assert(result.circuit_built && result.simulation_converged);
  assert(result.post_layout_attempted);
  assert(result.post_layout.status == COPPER_PCB_POST_LAYOUT_OK);
  assert(result.post_layout.converged);
  assert(result.post_layout.electrical_analysis.attempted);
  assert(result.post_layout.electrical_analysis.mode ==
         COPPER_ELECTRICAL_ANALYSIS_DC_OPERATING_POINT);
  assert(result.post_layout.electrical_analysis.status ==
         COPPER_ELECTRICAL_ANALYSIS_OK);
  assert(result.post_layout.electrical_analysis.solver_status == MNA_OK);
  assert(result.post_layout.used_upper_resistance_bounds);
  assert(result.post_layout.branch_count == 6u);
  assert(result.post_layout.simulated_branch_count == 6u);
  assert(result.post_layout.terminal_count == 4u);
  assert(result.post_layout.total_copper_loss_w > 0.0);
  assert(result.post_layout.circuit.element_count == 8u);
  for (size_t bi = 0u; bi < result.post_layout.network.branch_count; ++bi) {
    const CopperPcbNetworkBranch *branch =
        &result.post_layout.network.branches[bi];
    assert(branch->has_resistance);
    assert(branch->resistance_upper_pico_ohm > 0u);
    if (branch->kind == PCB_NETWORK_BRANCH_PAD_PLATING) {
      assert(branch->thickness_nm == 20000u);
      assert(branch->length_upper_nm == 1600000u);
    }
  }

  /* Missing plating data must never be silently replaced by ideal barrels. */
  options.post_layout_options.physics.barrel_plating_thickness_nm = 0;
  EngineeringLoopResult incomplete_result;
  EngineeringLoopStatus incomplete_status = engineering_loop_run(
      &arena, &topology, bindings, 2u, &board, &board_diag, NULL, &options,
      &incomplete_result);
  assert(incomplete_status == ENGINEERING_LOOP_OK);
  assert(incomplete_result.status == ENGINEERING_LOOP_PARTIAL);
  assert(incomplete_result.post_layout_attempted);
  assert(incomplete_result.post_layout.status == COPPER_PCB_POST_LAYOUT_PARTIAL);
  assert(!incomplete_result.post_layout.converged);

  arena_destroy(&arena);
}

int main(void) {
  test_simple_dc_board_runs_post_layout_mna();
  test_two_layer_through_hole_board_runs_post_layout_mna();
  puts("Copper post-layout DC MNA tests: PASS");
  return 0;
}
