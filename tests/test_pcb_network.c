#ifdef NDEBUG
#undef NDEBUG
#endif
#include "pcb_network.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void setup_pad(BoardPad *pad, const char *number, G2Point position) {
  memset(pad, 0, sizeof(*pad));
  pad->footprint = UINT32_MAX;
  pad->number = number;
  pad->type = BOARD_PAD_SMD;
  pad->shape = BOARD_PAD_CIRCLE;
  pad->pos = position;
  pad->size = (G2Point){600000, 600000};
  pad->rotation_exact = true;
  pad->layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  pad->net = 1u;
}

static void test_endpoint_connected_track_builds_resistance_branch(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardPad pads[2];
  setup_pad(&pads[0], "1", (G2Point){0, 0});
  setup_pad(&pads[1], "2", (G2Point){10000000, 0});
  BoardTrack track;
  memset(&track, 0, sizeof(track));
  track.a = pads[0].pos;
  track.b = pads[1].pos;
  track.width = 250000;
  track.layer = BOARD_LAYER_F_CU;
  track.net = 1u;
  board.nets = &net;
  board.net_count = 1u;
  board.pads = pads;
  board.pad_count = 2u;
  board.tracks = &track;
  board.track_count = 1u;

  CopperConnectivityGraphNode nodes[3];
  memset(nodes, 0, sizeof(nodes));
  nodes[0].object = copper_board_ref_pad(&board, 0u);
  nodes[1].object = copper_board_ref_pad(&board, 1u);
  nodes[2].object = copper_board_ref_track(&board, 0u);
  for (size_t i = 0u; i < 3u; ++i) {
    nodes[i].net_id = 1u;
    nodes[i].layer_mask = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
    nodes[i].geometry_supported = true;
  }
  CopperConnectivityGraphContact contacts[2] = {
      {0u, 2u, 1u, BOARD_LAYER_BIT(BOARD_LAYER_F_CU)},
      {1u, 2u, 1u, BOARD_LAYER_BIT(BOARD_LAYER_F_CU)}};
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = nodes;
  graph.node_count = 3u;
  graph.node_capacity = 3u;
  graph.contacts = contacts;
  graph.contact_count = 2u;
  graph.contact_capacity = 2u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 8u;
  options.max_branches = 8u;
  copper_pcb_physics_config_init(&options.physics);
  options.physics.copper_thickness_nm_by_layer[BOARD_LAYER_F_CU] = 35000;

  Arena arena;
  arena_init(&arena, 16384u);
  CopperPcbNetwork network;
  CopperPcbNetworkStatus status = copper_pcb_network_build(
      &board, &graph, &options, &arena, &network);
  assert(status == PCB_NETWORK_OK);
  assert(network.complete && network.coverage == PCB_NETWORK_COMPLETE);
  assert(network.node_count == 2u);
  assert(network.branch_count == 1u);
  assert(network.branches[0].kind == PCB_NETWORK_BRANCH_TRACK);
  assert(network.branches[0].has_resistance);
  assert(network.branches[0].resistance_upper_pico_ohm > 0u);
  CopperPcbTrackResistance expected_resistance;
  assert(copper_pcb_track_resistance(
             track.a, track.b, track.width,
             options.physics.copper_thickness_nm_by_layer[BOARD_LAYER_F_CU],
             &options.physics.material, options.physics.temperature_milli_c,
             &expected_resistance) == COPPER_PCB_PHYSICS_OK);
  assert(network.branches[0].resistance_lower_pico_ohm ==
         expected_resistance.resistance_lower_pico_ohm);
  assert(network.branches[0].resistance_upper_pico_ohm ==
         expected_resistance.resistance_upper_pico_ohm);
  assert(network.nodes[0].incident_branch_count == 1u);
  assert(network.nodes[1].incident_branch_count == 1u);
  assert(network.nodes[0].is_terminal && network.nodes[1].is_terminal);
  arena_destroy(&arena);
}

static void test_integer_track_crossing_splits_both_conductors(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardTrack tracks[2];
  memset(tracks, 0, sizeof(tracks));
  tracks[0].a = (G2Point){0, 5000000};
  tracks[0].b = (G2Point){10000000, 5000000};
  tracks[1].a = (G2Point){5000000, 0};
  tracks[1].b = (G2Point){5000000, 10000000};
  for (size_t i = 0u; i < 2u; ++i) {
    tracks[i].width = 200000;
    tracks[i].layer = BOARD_LAYER_F_CU;
    tracks[i].net = 1u;
  }
  board.nets = &net;
  board.net_count = 1u;
  board.tracks = tracks;
  board.track_count = 2u;

  CopperConnectivityGraphNode nodes[2];
  memset(nodes, 0, sizeof(nodes));
  for (size_t i = 0u; i < 2u; ++i) {
    nodes[i].object = copper_board_ref_track(&board, (uint32_t)i);
    nodes[i].net_id = 1u;
    nodes[i].layer_mask = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
    nodes[i].geometry_supported = true;
  }
  CopperConnectivityGraphContact contact = {
      0u, 1u, 1u, BOARD_LAYER_BIT(BOARD_LAYER_F_CU)};
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = nodes;
  graph.node_count = 2u;
  graph.node_capacity = 2u;
  graph.contacts = &contact;
  graph.contact_count = 1u;
  graph.contact_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 8u;
  options.max_branches = 8u;
  copper_pcb_physics_config_init(&options.physics);
  options.physics.copper_thickness_nm_by_layer[BOARD_LAYER_F_CU] = 35000;

  Arena arena;
  arena_init(&arena, 16384u);
  CopperPcbNetwork network;
  CopperPcbNetworkStatus status = copper_pcb_network_build(
      &board, &graph, &options, &arena, &network);
  assert(status == PCB_NETWORK_OK);
  assert(network.complete);
  assert(network.unresolved_contact_count == 0u);
  assert(network.unresolved_junction_count == 0u);
  assert(network.centerline_point_contact_count == 1u);
  assert(network.centerline_overlap_contact_count == 0u);
  assert(network.stroke_only_contact_count == 0u);
  assert(network.exact_junctions_complete);
  assert(network.node_count == 5u);
  assert(network.branch_count == 4u);
  size_t junction_count = 0u;
  for (size_t i = 0u; i < network.node_count; ++i) {
    if (network.nodes[i].is_junction) {
      ++junction_count;
      assert(network.nodes[i].kind == PCB_NETWORK_NODE_JUNCTION);
      assert(network.nodes[i].position.x == 5000000);
      assert(network.nodes[i].position.y == 5000000);
      assert(network.nodes[i].incident_branch_count == 4u);
    }
  }
  assert(junction_count == 1u);
  for (size_t i = 0u; i < network.branch_count; ++i) {
    assert(network.branches[i].has_resistance);
    assert(network.branches[i].length_lower_nm == 5000000u);
  }
  arena_destroy(&arena);
}

static void test_fractional_rational_crossing_is_not_snapped(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardTrack tracks[2];
  memset(tracks, 0, sizeof(tracks));
  tracks[0].a = (G2Point){0, 0};
  tracks[0].b = (G2Point){3, 2};
  tracks[1].a = (G2Point){0, 2};
  tracks[1].b = (G2Point){3, 0};
  for (size_t i = 0u; i < 2u; ++i) {
    tracks[i].width = 1;
    tracks[i].layer = BOARD_LAYER_F_CU;
    tracks[i].net = 1u;
  }
  board.nets = &net;
  board.net_count = 1u;
  board.tracks = tracks;
  board.track_count = 2u;

  CopperConnectivityGraphNode nodes[2];
  memset(nodes, 0, sizeof(nodes));
  for (size_t i = 0u; i < 2u; ++i) {
    nodes[i].object = copper_board_ref_track(&board, (uint32_t)i);
    nodes[i].net_id = 1u;
    nodes[i].layer_mask = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
    nodes[i].geometry_supported = true;
  }
  CopperConnectivityGraphContact contact = {
      0u, 1u, 1u, BOARD_LAYER_BIT(BOARD_LAYER_F_CU)};
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = nodes;
  graph.node_count = 2u;
  graph.node_capacity = 2u;
  graph.contacts = &contact;
  graph.contact_count = 1u;
  graph.contact_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 8u;
  options.max_branches = 8u;
  copper_pcb_physics_config_init(&options.physics);
  options.physics.copper_thickness_nm_by_layer[BOARD_LAYER_F_CU] = 1;

  Arena arena;
  arena_init(&arena, 16384u);
  CopperPcbNetwork network;
  assert(copper_pcb_network_build(&board, &graph, &options, &arena,
                                  &network) == PCB_NETWORK_PARTIAL);
  assert(!network.complete);
  assert(network.unresolved_contact_count == 1u);
  assert(network.unresolved_junction_count == 1u);
  assert(network.centerline_point_contact_count == 1u);
  assert(network.branch_count == 2u);
  assert(!network.exact_junctions_complete);
  for (size_t i = 0u; i < network.node_count; ++i)
    assert(!network.nodes[i].is_junction);
  arena_destroy(&arena);
}

static void test_collinear_overlap_is_not_collapsed_to_a_point(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardTrack tracks[2];
  memset(tracks, 0, sizeof(tracks));
  tracks[0].a = (G2Point){0, 0};
  tracks[0].b = (G2Point){10000000, 0};
  tracks[1].a = (G2Point){5000000, 0};
  tracks[1].b = (G2Point){15000000, 0};
  for (size_t i = 0u; i < 2u; ++i) {
    tracks[i].width = 200000;
    tracks[i].layer = BOARD_LAYER_F_CU;
    tracks[i].net = 1u;
  }
  board.nets = &net;
  board.net_count = 1u;
  board.tracks = tracks;
  board.track_count = 2u;

  CopperConnectivityGraphNode nodes[2];
  memset(nodes, 0, sizeof(nodes));
  for (size_t i = 0u; i < 2u; ++i) {
    nodes[i].object = copper_board_ref_track(&board, (uint32_t)i);
    nodes[i].net_id = 1u;
    nodes[i].layer_mask = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
    nodes[i].geometry_supported = true;
  }
  CopperConnectivityGraphContact contact = {
      0u, 1u, 1u, BOARD_LAYER_BIT(BOARD_LAYER_F_CU)};
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = nodes;
  graph.node_count = 2u;
  graph.node_capacity = 2u;
  graph.contacts = &contact;
  graph.contact_count = 1u;
  graph.contact_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 8u;
  options.max_branches = 8u;
  copper_pcb_physics_config_init(&options.physics);
  options.physics.copper_thickness_nm_by_layer[BOARD_LAYER_F_CU] = 35000;

  Arena arena;
  arena_init(&arena, 16384u);
  CopperPcbNetwork network;
  assert(copper_pcb_network_build(&board, &graph, &options, &arena,
                                  &network) == PCB_NETWORK_PARTIAL);
  assert(network.centerline_overlap_contact_count == 1u);
  assert(network.centerline_point_contact_count == 0u);
  assert(network.stroke_only_contact_count == 0u);
  assert(!network.exact_junctions_complete);
  arena_destroy(&arena);
}

static void test_stroke_only_contact_remains_unresolved(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardTrack tracks[2];
  memset(tracks, 0, sizeof(tracks));
  tracks[0].a = (G2Point){0, 0};
  tracks[0].b = (G2Point){10000000, 0};
  tracks[1].a = (G2Point){0, 150000};
  tracks[1].b = (G2Point){10000000, 150000};
  for (size_t i = 0u; i < 2u; ++i) {
    tracks[i].width = 200000;
    tracks[i].layer = BOARD_LAYER_F_CU;
    tracks[i].net = 1u;
  }
  board.nets = &net;
  board.net_count = 1u;
  board.tracks = tracks;
  board.track_count = 2u;

  CopperConnectivityGraphNode nodes[2];
  memset(nodes, 0, sizeof(nodes));
  for (size_t i = 0u; i < 2u; ++i) {
    nodes[i].object = copper_board_ref_track(&board, (uint32_t)i);
    nodes[i].net_id = 1u;
    nodes[i].layer_mask = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
    nodes[i].geometry_supported = true;
  }
  CopperConnectivityGraphContact contact = {
      0u, 1u, 1u, BOARD_LAYER_BIT(BOARD_LAYER_F_CU)};
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = nodes;
  graph.node_count = 2u;
  graph.node_capacity = 2u;
  graph.contacts = &contact;
  graph.contact_count = 1u;
  graph.contact_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 8u;
  options.max_branches = 8u;
  copper_pcb_physics_config_init(&options.physics);
  options.physics.copper_thickness_nm_by_layer[BOARD_LAYER_F_CU] = 35000;

  Arena arena;
  arena_init(&arena, 16384u);
  CopperPcbNetwork network;
  assert(copper_pcb_network_build(&board, &graph, &options, &arena,
                                  &network) == PCB_NETWORK_PARTIAL);
  assert(network.stroke_only_contact_count == 1u);
  assert(network.centerline_point_contact_count == 0u);
  assert(network.centerline_overlap_contact_count == 0u);
  assert(!network.exact_junctions_complete);
  arena_destroy(&arena);
}

static void test_missing_stackup_thickness_keeps_resistance_unverified(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardTrack track;
  memset(&track, 0, sizeof(track));
  track.a = (G2Point){0, 0};
  track.b = (G2Point){1000000, 0};
  track.width = 200000;
  track.layer = BOARD_LAYER_F_CU;
  track.net = 1u;
  board.nets = &net;
  board.net_count = 1u;
  board.tracks = &track;
  board.track_count = 1u;
  CopperConnectivityGraphNode node;
  memset(&node, 0, sizeof(node));
  node.object = copper_board_ref_track(&board, 0u);
  node.net_id = 1u;
  node.layer_mask = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  node.geometry_supported = true;
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = &node;
  graph.node_count = 1u;
  graph.node_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;
  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 4u;
  options.max_branches = 4u;
  copper_pcb_physics_config_init(&options.physics);
  Arena arena;
  arena_init(&arena, 8192u);
  CopperPcbNetwork network;
  CopperPcbNetworkStatus status = copper_pcb_network_build(
      &board, &graph, &options, &arena, &network);
  assert(status == PCB_NETWORK_PARTIAL);
  assert(!network.complete);
  assert(network.branch_count == 1u);
  assert(!network.branches[0].has_resistance);
  assert(!network.electrical_parameters_complete);
  arena_destroy(&arena);
}

static void test_through_hole_pad_plating_is_serial_between_layers(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardPad pad;
  setup_pad(&pad, "1", (G2Point){1000000, 2000000});
  pad.type = BOARD_PAD_THRU;
  pad.layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU) |
               BOARD_LAYER_BIT(BOARD_LAYER_B_CU);
  pad.drill = (G2Point){600000, 600000};
  BoardLayerInfo layers[2] = {
      {0u, BOARD_LAYER_F_CU, BOARD_LAYER_TYPE_SIGNAL, NULL},
      {31u, BOARD_LAYER_B_CU, BOARD_LAYER_TYPE_SIGNAL, NULL}};
  board.layers = layers;
  board.layer_count = 2u;
  board.rules.copper_layers = 2u;
  board.rules.board_thickness = 1600000;
  board.nets = &net;
  board.net_count = 1u;
  board.pads = &pad;
  board.pad_count = 1u;

  CopperConnectivityGraphNode node;
  memset(&node, 0, sizeof(node));
  node.object = copper_board_ref_pad(&board, 0u);
  node.net_id = 1u;
  node.layer_mask = pad.layers;
  node.geometry_supported = true;
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = &node;
  graph.node_count = 1u;
  graph.node_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 4u;
  options.max_branches = 4u;
  copper_pcb_physics_config_init(&options.physics);
  options.physics.barrel_plating_thickness_nm = 20000;

  Arena arena;
  arena_init(&arena, 8192u);
  CopperPcbNetwork network;
  CopperPcbNetworkStatus status = copper_pcb_network_build(
      &board, &graph, &options, &arena, &network);
  assert(status == PCB_NETWORK_OK);
  assert(network.node_count == 2u);
  assert(network.branch_count == 1u);
  assert(network.branches[0].kind == PCB_NETWORK_BRANCH_PAD_PLATING);
  assert(network.branches[0].node_a != network.branches[0].node_b);
  assert(network.branches[0].layer_mask ==
         (BOARD_LAYER_BIT(BOARD_LAYER_F_CU) |
          BOARD_LAYER_BIT(BOARD_LAYER_B_CU)));
  assert(network.branches[0].has_resistance);
  assert(network.branches[0].resistance_upper_pico_ohm > 0u);
  assert(network.branches[0].length_upper_nm == 1600000u);
  assert(network.branches[0].thickness_nm == 20000u);
  assert(network.electrical_parameters_complete);
  arena_destroy(&arena);
}

static void test_via_barrel_uses_adjacent_serial_layer_branches(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardVia via;
  memset(&via, 0, sizeof(via));
  via.pos = (G2Point){3000000, 4000000};
  via.size = 800000;
  via.drill = 300000;
  via.from = BOARD_LAYER_F_CU;
  via.to = BOARD_LAYER_B_CU;
  via.net = 1u;
  via.plated = true;
  via.type = BOARD_VIA_THROUGH;
  board.nets = &net;
  board.net_count = 1u;
  board.vias = &via;
  board.via_count = 1u;

  CopperConnectivityGraphNode node;
  memset(&node, 0, sizeof(node));
  node.object = copper_board_ref_via(&board, 0u);
  node.net_id = 1u;
  node.layer_mask = UINT64_MAX;
  node.geometry_supported = true;
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = &node;
  graph.node_count = 1u;
  graph.node_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 40u;
  options.max_branches = 40u;
  copper_pcb_physics_config_init(&options.physics);

  Arena arena;
  arena_init(&arena, 16384u);
  CopperPcbNetwork network;
  CopperPcbNetworkStatus status = copper_pcb_network_build(
      &board, &graph, &options, &arena, &network);
  assert(status == PCB_NETWORK_PARTIAL);
  assert(network.node_count == 32u);
  assert(network.branch_count == 31u);
  for (size_t i = 1u; i < network.branch_count; ++i) {
    assert(network.branches[i - 1u].node_b ==
           network.branches[i].node_a);
  }
  assert(network.branches[0].layer == BOARD_LAYER_F_CU);
  assert(network.branches[0].layer_mask ==
         (BOARD_LAYER_BIT(BOARD_LAYER_F_CU) |
          BOARD_LAYER_BIT(BOARD_LAYER_IN1_CU)));
  assert(!network.electrical_parameters_complete);
  arena_destroy(&arena);
}


static void test_two_layer_via_barrel_gets_conservative_resistance(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardVia via;
  memset(&via, 0, sizeof(via));
  via.pos = (G2Point){3000000, 4000000};
  via.size = 800000;
  via.drill = 300000;
  via.from = BOARD_LAYER_F_CU;
  via.to = BOARD_LAYER_B_CU;
  via.net = 1u;
  via.plated = true;
  via.type = BOARD_VIA_THROUGH;
  BoardLayerInfo layers[2] = {
      {0u, BOARD_LAYER_F_CU, BOARD_LAYER_TYPE_SIGNAL, NULL},
      {31u, BOARD_LAYER_B_CU, BOARD_LAYER_TYPE_SIGNAL, NULL}};
  board.layers = layers;
  board.layer_count = 2u;
  board.rules.copper_layers = 2u;
  board.rules.board_thickness = 1600000;
  board.nets = &net;
  board.net_count = 1u;
  board.vias = &via;
  board.via_count = 1u;

  CopperConnectivityGraphNode node;
  memset(&node, 0, sizeof(node));
  node.object = copper_board_ref_via(&board, 0u);
  node.net_id = 1u;
  node.layer_mask = BOARD_LAYER_BIT(BOARD_LAYER_F_CU) |
                    BOARD_LAYER_BIT(BOARD_LAYER_B_CU);
  node.geometry_supported = true;
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = &node;
  graph.node_count = 1u;
  graph.node_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 4u;
  options.max_branches = 4u;
  copper_pcb_physics_config_init(&options.physics);
  options.physics.barrel_plating_thickness_nm = 20000;
  Arena arena;
  arena_init(&arena, 8192u);
  CopperPcbNetwork network;
  assert(copper_pcb_network_build(&board, &graph, &options, &arena,
                                  &network) == PCB_NETWORK_OK);
  assert(network.complete);
  assert(network.node_count == 2u);
  assert(network.branch_count == 1u);
  assert(network.branches[0].kind == PCB_NETWORK_BRANCH_VIA_BARREL);
  assert(network.branches[0].has_resistance);
  assert(network.branches[0].resistance_upper_pico_ohm > 0u);
  assert(network.branches[0].length_upper_nm == 1600000u);
  arena_destroy(&arena);
}

static void test_arc_tracks_and_zones_keep_network_unverified(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardArcTrack arc;
  memset(&arc, 0, sizeof(arc));
  arc.net = 1u;
  arc.layer = BOARD_LAYER_F_CU;
  arc.width = 200000;
  BoardZone zone;
  memset(&zone, 0, sizeof(zone));
  zone.net = 1u;
  zone.layer = BOARD_LAYER_F_CU;
  board.nets = &net;
  board.net_count = 1u;
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;
  board.zones = &zone;
  board.zone_count = 1u;

  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 4u;
  options.max_branches = 4u;
  copper_pcb_physics_config_init(&options.physics);

  Arena arena;
  arena_init(&arena, 8192u);
  CopperPcbNetwork network;
  CopperPcbNetworkStatus status = copper_pcb_network_build(
      &board, &graph, &options, &arena, &network);
  assert(status == PCB_NETWORK_PARTIAL);
  assert(!network.complete);
  assert(!network.topology_complete);
  assert(!network.exact_junctions_complete);
  assert(network.unsupported_geometry_count >= 2u);
  arena_destroy(&arena);
}

static void test_offset_through_hole_pad_is_not_given_false_exact_barrel(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "N1"};
  BoardPad pad;
  setup_pad(&pad, "1", (G2Point){1000000, 2000000});
  pad.type = BOARD_PAD_THRU;
  pad.layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU) |
               BOARD_LAYER_BIT(BOARD_LAYER_B_CU);
  pad.drill = (G2Point){600000, 600000};
  pad.drill_offset = (G2Point){100000, 0};
  board.nets = &net;
  board.net_count = 1u;
  board.pads = &pad;
  board.pad_count = 1u;

  CopperConnectivityGraphNode node;
  memset(&node, 0, sizeof(node));
  node.object = copper_board_ref_pad(&board, 0u);
  node.net_id = 1u;
  node.layer_mask = pad.layers;
  node.geometry_supported = true;
  CopperConnectivityGraph graph;
  memset(&graph, 0, sizeof(graph));
  graph.nodes = &node;
  graph.node_count = 1u;
  graph.node_capacity = 1u;
  graph.geometry_complete = true;
  graph.contacts_complete = true;
  graph.complete = true;

  CopperPcbNetworkOptions options;
  memset(&options, 0, sizeof(options));
  options.max_nodes = 4u;
  options.max_branches = 4u;
  copper_pcb_physics_config_init(&options.physics);

  Arena arena;
  arena_init(&arena, 8192u);
  CopperPcbNetwork network;
  CopperPcbNetworkStatus status = copper_pcb_network_build(
      &board, &graph, &options, &arena, &network);
  assert(status == PCB_NETWORK_PARTIAL);
  assert(network.branch_count == 0u);
  assert(!network.topology_complete);
  assert(!network.exact_junctions_complete);
  arena_destroy(&arena);
}

int main(void) {
  test_endpoint_connected_track_builds_resistance_branch();
  test_integer_track_crossing_splits_both_conductors();
  test_fractional_rational_crossing_is_not_snapped();
  test_collinear_overlap_is_not_collapsed_to_a_point();
  test_stroke_only_contact_remains_unresolved();
  test_missing_stackup_thickness_keeps_resistance_unverified();
  test_through_hole_pad_plating_is_serial_between_layers();
  test_via_barrel_uses_adjacent_serial_layer_branches();
  test_two_layer_via_barrel_gets_conservative_resistance();
  test_arc_tracks_and_zones_keep_network_unverified();
  test_offset_through_hole_pad_is_not_given_false_exact_barrel();
  puts("Copper PCB network tests: PASS");
  return 0;
}
