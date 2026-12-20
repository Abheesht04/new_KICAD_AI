#ifdef NDEBUG
#undef NDEBUG
#endif
#include "router.h"
#include "route_search.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_odd_nanometre_track_expansion_is_conservative(void) {
  Arena arena;
  arena_init(&arena, 1u << 20u);

  Board board;
  memset(&board, 0, sizeof(board));

  BoardNet nets[2] = {{1u, "TARGET"}, {2u, "OBSTACLE"}};
  board.nets = nets;
  board.net_count = 2u;

  BoardEdge edge;
  memset(&edge, 0, sizeof(edge));
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){10, 10};
  board.edges = &edge;
  board.edge_count = 1u;

  /*
   * Both widths are 1 nm. Each conductor occupies a conservative
   * ceil(1/2)=1 nm radius, so the required centerline separation is 2 nm.
   * The direct y=5 route is only 1 nm from this track and must be blocked.
   * The router can still find a route one grid row below it.
   */
  BoardTrack obstacle;
  memset(&obstacle, 0, sizeof(obstacle));
  obstacle.a = (G2Point){4, 6};
  obstacle.b = (G2Point){6, 6};
  obstacle.width = 1;
  obstacle.layer = BOARD_LAYER_F_CU;
  obstacle.net = 2u;
  board.tracks = &obstacle;
  board.track_count = 1u;

  RouterOptions options;
  memset(&options, 0, sizeof(options));
  options.layer = BOARD_LAYER_F_CU;
  options.net = 1u;
  options.grid_pitch_nm = 1;
  options.trace_width_nm = 1;
  options.clearance_nm = 0;
  options.edge_clearance_nm = 0;
  options.max_cells = 256u;

  RouterResult result;
  RouterStatus status = copper_route_astar(
      &board, (G2Point){2, 5}, (G2Point){8, 5}, &options, &arena, &result);
  assert(status == ROUTER_OK);
  assert(result.point_count >= 3u);

  bool used_clearance_detour = false;
  for (size_t i = 0; i < result.point_count; ++i) {
    if (result.points[i].y <= 4)
      used_clearance_detour = true;
    assert(!(result.points[i].x >= 4 && result.points[i].x <= 6 &&
             result.points[i].y == 5));
  }
  assert(used_clearance_detour);

  arena_destroy(&arena);
}

static void test_multi_net_route_plan_uses_staged_tracks(void) {
  Arena arena;
  arena_init(&arena, 1u << 20u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "ROUTE"};
  BoardEdge edge;
  memset(&edge, 0, sizeof(edge));
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){10000000, 10000000};
  BoardPad pads[2];
  memset(pads, 0, sizeof(pads));
  pads[0].type = BOARD_PAD_SMD;
  pads[0].shape = BOARD_PAD_CIRCLE;
  pads[0].pos = (G2Point){2000000, 5000000};
  pads[0].size = (G2Point){500000, 500000};
  pads[0].layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  pads[0].net = 1u;
  pads[0].number = "1";
  pads[1] = pads[0];
  pads[1].pos = (G2Point){8000000, 5000000};
  pads[1].number = "2";
  board.nets = &net;
  board.net_count = 1u;
  board.edges = &edge;
  board.edge_count = 1u;
  board.pads = pads;
  board.pad_count = 2u;

  const uint32_t terminals[] = {1u, 0u, 1u};
  CopperRouteConnection connection;
  memset(&connection, 0, sizeof(connection));
  connection.net_id = 1u;
  connection.terminal_pad_indices = terminals;
  connection.terminal_count = 3u;
  connection.priority = 10;
  connection.trace_width_nm = 200000;
  connection.clearance_nm = 100000;

  CopperRoutePlanOptions options;
  memset(&options, 0, sizeof(options));
  options.layer = BOARD_LAYER_F_CU;
  options.grid_pitch_nm = 500000;
  options.max_cells_per_route = 1024u;
  options.max_total_expanded_nodes = 4096u;
  options.max_total_route_segments = 128u;

  CopperRoutePlanResult result;
  RouterStatus status =
      copper_route_plan(&board, &connection, 1u, &options, &arena, &result);
  assert(status == ROUTER_OK);
  assert(result.complete);
  assert(result.net_count == 1u);
  assert(result.branch_count == 1u);
  assert(result.nets[0].terminal_count == 2u);
  assert(result.nets[0].routed_terminal_count == 2u);
  assert(result.generated_track_count > 0u);
  assert(result.branches[0].route.status == ROUTER_OK);
  /* The caller's board remains immutable. */
  assert(board.track_count == 0u);
  assert(board.tracks == NULL);

  arena_destroy(&arena);
}

static void test_multi_terminal_route_plan_starts_with_nearest_pair(void) {
  Arena arena;
  arena_init(&arena, 1u << 20u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "TREE"};
  BoardEdge edge;
  memset(&edge, 0, sizeof(edge));
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){10000000, 10000000};

  BoardPad pads[3];
  memset(pads, 0, sizeof(pads));
  const G2Point positions[3] = {
      {2000000, 5000000}, {8000000, 5000000}, {8000000, 8000000}};
  for (size_t i = 0u; i < 3u; ++i) {
    pads[i].type = BOARD_PAD_SMD;
    pads[i].shape = BOARD_PAD_CIRCLE;
    pads[i].pos = positions[i];
    pads[i].size = (G2Point){500000, 500000};
    pads[i].layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
    pads[i].net = 1u;
  }
  board.nets = &net;
  board.net_count = 1u;
  board.edges = &edge;
  board.edge_count = 1u;
  board.pads = pads;
  board.pad_count = 3u;

  const uint32_t terminals[] = {0u, 1u, 2u};
  CopperRouteConnection connection = {0};
  connection.net_id = 1u;
  connection.terminal_pad_indices = terminals;
  connection.terminal_count = 3u;
  connection.trace_width_nm = 200000;
  connection.clearance_nm = 100000;

  CopperRoutePlanOptions options = {0};
  options.layer = BOARD_LAYER_F_CU;
  options.grid_pitch_nm = 500000;
  options.max_cells_per_route = 1024u;
  options.max_total_route_segments = 128u;
  options.continue_after_failure = true;

  CopperRoutePlanResult result;
  RouterStatus status =
      copper_route_plan(&board, &connection, 1u, &options, &arena, &result);

  assert(status == ROUTER_OK);
  assert(result.complete);
  assert(result.net_count == 1u);
  assert(result.branch_count == 2u);
  assert(result.nets[0].terminal_count == 3u);
  assert(result.nets[0].routed_terminal_count == 3u);
  /* Pads 1 and 2 are nearest, so the planner must not blindly root at 0. */
  assert(result.branches[0].source_pad_index == 1u);
  assert(result.branches[0].target_pad_index == 2u);
  assert(result.branches[1].route.status == ROUTER_OK);
  assert(result.generated_track_count > 0u);
  assert(board.track_count == 0u);

  arena_destroy(&arena);
}

static void test_route_plan_enforces_global_expansion_budget(void) {
  Arena arena;
  arena_init(&arena, 1u << 20u);
  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "ROUTE"};
  BoardEdge edge;
  memset(&edge, 0, sizeof(edge));
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){10000000, 10000000};
  BoardPad pads[2];
  memset(pads, 0, sizeof(pads));
  pads[0].type = BOARD_PAD_SMD;
  pads[0].shape = BOARD_PAD_CIRCLE;
  pads[0].pos = (G2Point){2000000, 5000000};
  pads[0].size = (G2Point){500000, 500000};
  pads[0].layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  pads[0].net = 1u;
  pads[1] = pads[0];
  pads[1].pos = (G2Point){8000000, 5000000};
  board.nets = &net;
  board.net_count = 1u;
  board.edges = &edge;
  board.edge_count = 1u;
  board.pads = pads;
  board.pad_count = 2u;
  const uint32_t terminals[] = {0u, 1u};
  CopperRouteConnection connection = {0};
  connection.net_id = 1u;
  connection.terminal_pad_indices = terminals;
  connection.terminal_count = 2u;
  connection.trace_width_nm = 200000;
  connection.clearance_nm = 100000;
  CopperRoutePlanOptions options = {0};
  options.layer = BOARD_LAYER_F_CU;
  options.grid_pitch_nm = 500000;
  options.max_cells_per_route = 1024u;
  options.max_total_expanded_nodes = 1u;
  options.max_total_route_segments = 128u;
  options.continue_after_failure = true;
  CopperRoutePlanResult result;
  RouterStatus status =
      copper_route_plan(&board, &connection, 1u, &options, &arena, &result);
  assert(status == ROUTER_ERR_LIMIT);
  assert(!result.complete);
  assert(result.branch_count == 1u);
  assert(result.branches[0].route.status == ROUTER_ERR_LIMIT);
  assert(result.expanded_nodes_total == 1u);
  arena_destroy(&arena);
}

static void test_route_plan_continues_after_failed_net(void) {
  Arena arena;
  arena_init(&arena, 1u << 22u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet nets[3] = {{1u, "BLOCKED"}, {2u, "ROUTEABLE"}, {3u, "WALL"}};
  BoardEdge edge;
  memset(&edge, 0, sizeof(edge));
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){20000000, 20000000};

  BoardPad pads[4];
  memset(pads, 0, sizeof(pads));
  const G2Point positions[4] = {{4000000, 10000000},
                                {16000000, 10000000},
                                {3000000, 3000000},
                                {7000000, 3000000}};
  const uint32_t pad_nets[4] = {1u, 1u, 2u, 2u};
  for (size_t i = 0u; i < 4u; ++i) {
    pads[i].type = BOARD_PAD_SMD;
    pads[i].shape = BOARD_PAD_CIRCLE;
    pads[i].pos = positions[i];
    pads[i].size = (G2Point){500000, 500000};
    pads[i].layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
    pads[i].net = pad_nets[i];
  }

  /* The obstacle extends beyond the board edges: BLOCKED cannot route
   * around it. ROUTEABLE is entirely on the left side and must still run. */
  BoardTrack wall;
  memset(&wall, 0, sizeof(wall));
  wall.a = (G2Point){10000000, -2000000};
  wall.b = (G2Point){10000000, 22000000};
  wall.width = 1000000;
  wall.layer = BOARD_LAYER_F_CU;
  wall.net = 3u;

  board.nets = nets;
  board.net_count = 3u;
  board.edges = &edge;
  board.edge_count = 1u;
  board.pads = pads;
  board.pad_count = 4u;
  board.tracks = &wall;
  board.track_count = 1u;

  const uint32_t blocked_terminals[] = {0u, 1u};
  const uint32_t routeable_terminals[] = {2u, 3u};
  CopperRouteConnection connections[2];
  memset(connections, 0, sizeof(connections));
  connections[0].net_id = 1u;
  connections[0].terminal_pad_indices = blocked_terminals;
  connections[0].terminal_count = 2u;
  connections[0].priority = 100;
  connections[0].trace_width_nm = 200000;
  connections[0].clearance_nm = 200000;
  connections[1].net_id = 2u;
  connections[1].terminal_pad_indices = routeable_terminals;
  connections[1].terminal_count = 2u;
  connections[1].priority = 10;
  connections[1].trace_width_nm = 200000;
  connections[1].clearance_nm = 200000;

  CopperRoutePlanOptions options;
  memset(&options, 0, sizeof(options));
  options.layer = BOARD_LAYER_F_CU;
  options.grid_pitch_nm = 1000000;
  options.edge_clearance_nm = 1000000;
  options.max_cells_per_route = 4096u;
  options.max_total_route_segments = 10000u;
  options.continue_after_failure = true;

  CopperRoutePlanResult result;
  RouterStatus status =
      copper_route_plan(&board, connections, 2u, &options, &arena, &result);
  assert(status == ROUTER_ERR_NO_PATH);
  assert(!result.complete);
  assert(result.failed_net_count == 1u);
  assert(result.net_count == 2u);
  assert(result.nets[0].net_id == 1u);
  assert(result.nets[0].status == ROUTER_ERR_NO_PATH);
  assert(result.nets[1].net_id == 2u);
  assert(result.nets[1].status == ROUTER_OK);
  assert(result.generated_track_count > 0u);
  /* The planner stages its result and leaves the input board immutable. */
  assert(board.track_count == 1u);

  arena_destroy(&arena);
}

/* A copper wall blocks the top layer completely. Both SMD pads are on top;
   a successful route must descend, cross the wall, and return to top. */
static void test_two_layer_wavefront_wall(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board = {0};
  BoardNet nets[2] = {{1u, "SIGNAL"}, {2u, "WALL"}};
  BoardEdge edge = {0};
  edge.kind = BOARD_EDGE_RECT;
  edge.p1 = (G2Point){10000000, 10000000};
  BoardTrack wall = {0};
  wall.a = (G2Point){5000000, 0};
  wall.b = (G2Point){5000000, 10000000};
  wall.layer = BOARD_LAYER_F_CU;
  wall.net = 2u;
  wall.width = 400000;
  BoardPad pads[2] = {0};
  pads[0].type = BOARD_PAD_SMD;
  pads[0].shape = BOARD_PAD_CIRCLE;
  pads[0].size = (G2Point){600000, 600000};
  pads[0].pos = (G2Point){2000000, 5000000};
  pads[0].layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  pads[0].net = 1u;
  pads[0].number = "1";
  pads[1] = pads[0];
  pads[1].pos.x = 8000000;
  pads[1].number = "2";
  board.nets = nets;
  board.net_count = 2;
  board.edges = &edge;
  board.edge_count = 1;
  board.tracks = &wall;
  board.track_count = 1;
  board.pads = pads;
  board.pad_count = 2;
  board.rules.copper_layers = 2;
  const uint32_t terminals[2] = {0u, 1u};
  CopperRouteConnection c = {0};
  c.net_id = 1;
  c.terminal_pad_indices = terminals;
  c.terminal_count = 2;
  c.trace_width_nm = 200000;
  c.clearance_nm = 200000;
  CopperRoutePlanOptions o = {0};
  o.layer = BOARD_LAYER_F_CU;
  o.grid_pitch_nm = 250000;
  o.edge_clearance_nm = 200000;
  o.max_cells_per_route = 10000;
  o.max_total_route_segments = 1000;
  CopperRoutePlanResult r;
  assert(copper_route_plan(&board, &c, 1, &o, &arena, &r) ==
         ROUTER_ERR_NO_PATH);
  o.two_layer = true;
  o.via_size_nm = 600000;
  o.via_drill_nm = 300000;
  o.via_cost = 80;
  assert(copper_route_plan(&board, &c, 1, &o, &arena, &r) == ROUTER_OK);
  assert(r.complete && r.generated_via_count == 2 &&
         r.generated_track_count > 0);
  assert(board.track_count == 1 && board.via_count == 0);
  bool back = false;
  for (size_t i = 0; i < r.generated_track_count; ++i)
    if (r.generated_tracks[i].layer == BOARD_LAYER_B_CU)
      back = true;
  assert(back);
  /* A pad explicitly on the opposite layer must be reachable. */
  pads[1].layers = BOARD_LAYER_BIT(BOARD_LAYER_B_CU);
  assert(copper_route_plan(&board, &c, 1, &o, &arena, &r) == ROUTER_OK);
  assert(r.generated_via_count == 1);
  arena_destroy(&arena);
}

static void test_foreign_copper_zone_is_obstacle(void) {
  Arena arena;
  arena_init(&arena, 1u << 20u);

  Board board = {0};
  BoardNet nets[2] = {{1u, "TARGET"}, {2u, "FOREIGN"}};

  BoardEdge edge = {0};
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){10000000, 10000000};

  G2Point zone_points[4] = {{4000000, 4000000},
                            {6000000, 4000000},
                            {6000000, 6000000},
                            {4000000, 6000000}};

  BoardZone zone = {0};
  zone.net = 2u;
  zone.layer = BOARD_LAYER_F_CU;
  zone.layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  zone.first_pt = 0u;
  zone.pt_count = 4u;
  zone.clearance = 100000;

  board.nets = nets;
  board.net_count = 2u;
  board.edges = &edge;
  board.edge_count = 1u;
  board.zones = &zone;
  board.zone_count = 1u;
  board.zone_pts = zone_points;
  board.zone_pt_count = 4u;

  RouterOptions options = {0};
  options.layer = BOARD_LAYER_F_CU;
  options.net = 1u;
  options.grid_pitch_nm = 250000;
  options.trace_width_nm = 200000;
  options.clearance_nm = 100000;
  options.edge_clearance_nm = 100000;
  options.max_cells = 4096u;

  RouterResult result;

  RouterStatus status = copper_route_astar(&board, (G2Point){2000000, 5000000},
                                           (G2Point){8000000, 5000000},
                                           &options, &arena, &result);

  assert(status == ROUTER_OK);
  assert(result.point_count >= 3u);

  arena_destroy(&arena);
}

static void test_same_net_copper_zone_is_traversable(void) {
  Arena arena;
  arena_init(&arena, 1u << 20u);

  Board board = {0};
  BoardNet net = {1u, "TARGET"};

  BoardEdge edge = {0};
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){10000000, 10000000};

  G2Point zone_points[4] = {{4000000, 4000000},
                            {6000000, 4000000},
                            {6000000, 6000000},
                            {4000000, 6000000}};

  BoardZone zone = {0};
  zone.net = 1u;
  zone.layer = BOARD_LAYER_F_CU;
  zone.layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  zone.first_pt = 0u;
  zone.pt_count = 4u;

  board.nets = &net;
  board.net_count = 1u;
  board.edges = &edge;
  board.edge_count = 1u;
  board.zones = &zone;
  board.zone_count = 1u;
  board.zone_pts = zone_points;
  board.zone_pt_count = 4u;

  RouterOptions options = {0};
  options.layer = BOARD_LAYER_F_CU;
  options.net = 1u;
  options.grid_pitch_nm = 250000;
  options.trace_width_nm = 200000;
  options.clearance_nm = 100000;
  options.edge_clearance_nm = 100000;
  options.max_cells = 4096u;

  RouterResult result;

  RouterStatus status = copper_route_astar(&board, (G2Point){2000000, 5000000},
                                           (G2Point){8000000, 5000000},
                                           &options, &arena, &result);

  assert(status == ROUTER_OK);
  assert(result.point_count >= 2u);

  arena_destroy(&arena);
}


static void test_astar_avoids_negotiated_congestion_history(void) {
  Arena arena;
  arena_init(&arena, 1u << 20u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "TARGET"};
  BoardEdge edge;
  memset(&edge, 0, sizeof(edge));
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){10000000, 10000000};
  board.nets = &net;
  board.net_count = 1u;
  board.edges = &edge;
  board.edge_count = 1u;

  enum { COLS = 21, ROWS = 21 };
  uint16_t history[BOARD_LAYER_COUNT * COLS * ROWS];
  memset(history, 0, sizeof(history));
  size_t stride = COLS * ROWS;
  for (size_t x = 6; x <= 14; ++x)
    history[(size_t)BOARD_LAYER_F_CU * stride + 10u * COLS + x] = 32u;

  CopperRouteCongestionMap congestion = {
      .origin = {0, 0},
      .grid_pitch_nm = 500000,
      .columns = COLS,
      .rows = ROWS,
      .layer_stride = stride,
      .layer_count = BOARD_LAYER_COUNT,
      .history = history,
      .has_history = true
  };

  RouterOptions options;
  memset(&options, 0, sizeof(options));
  options.layer = BOARD_LAYER_F_CU;
  options.net = 1u;
  options.grid_pitch_nm = 500000;
  options.trace_width_nm = 200000;
  options.clearance_nm = 100000;
  options.edge_clearance_nm = 100000;
  options.max_cells = 1024u;
  options.congestion_map = &congestion;
  options.congestion_penalty = 30u;

  RouterResult result;
  RouterStatus status = copper_route_astar(
      &board, (G2Point){2000000, 5000000},
      (G2Point){8000000, 5000000}, &options, &arena, &result);

  assert(status == ROUTER_OK);
  assert(result.point_count >= 3u);

  bool detoured = false;
  for (size_t i = 0; i < result.point_count; ++i)
    if (result.points[i].y != 5000000)
      detoured = true;
  assert(detoured);

  arena_destroy(&arena);
}

static void test_route_search_runs_bounded_ripup_iterations(void) {
  Arena arena;
  arena_init(&arena, 8u << 20u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net = {1u, "ROUTE"};
  BoardEdge edge;
  memset(&edge, 0, sizeof(edge));
  edge.kind = BOARD_EDGE_RECT;
  edge.p0 = (G2Point){0, 0};
  edge.p1 = (G2Point){10000000, 10000000};
  BoardPad pads[2];
  BoardFootprint footprint;
  memset(&footprint, 0, sizeof(footprint));
  footprint.first_pad = 0u;
  footprint.pad_count = 2u;
  memset(pads, 0, sizeof(pads));
  pads[0].footprint = 0u;
  pads[0].type = BOARD_PAD_SMD;
  pads[0].shape = BOARD_PAD_CIRCLE;
  pads[0].pos = (G2Point){2000000, 5000000};
  pads[0].size = (G2Point){500000, 500000};
  pads[0].layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  pads[0].net = 1u;
  pads[0].number = "1";
  pads[1] = pads[0];
  pads[1].pos = (G2Point){8000000, 5000000};
  pads[1].number = "2";
  pads[1].footprint = 0u;
  board.nets = &net;
  board.net_count = 1u;
  board.edges = &edge;
  board.edge_count = 1u;
  board.footprints = &footprint;
  board.footprint_count = 1u;
  board.pads = pads;
  board.pad_count = 2u;

  uint32_t terminal_indices[2] = {0u, 1u};
  CopperRouteConnection connection;
  memset(&connection, 0, sizeof(connection));
  connection.net_id = 1u;
  connection.terminal_pad_indices = terminal_indices;
  connection.terminal_count = 2u;
  connection.priority = 10;
  connection.trace_width_nm = 200000;
  connection.clearance_nm = 100000;

  CopperRoutePlanOptions options;
  memset(&options, 0, sizeof(options));
  options.layer = BOARD_LAYER_F_CU;
  options.grid_pitch_nm = 500000;
  options.max_cells_per_route = 1024u;
  options.max_total_expanded_nodes = 10000u;
  options.max_total_route_segments = 128u;
  options.edge_clearance_nm = 100000;

  CopperRouteSearchResult result;
  RouterStatus status = copper_route_search(
      &board, &connection, 1u, &options, 3u, false,
      NULL, NULL, &arena, &result);

  /* The route planner creates candidates. The synthetic board retains a
     partial diagnostic plan, but cannot claim complete electrical closure. */
  assert(status == ROUTER_ERR_NO_PATH);
  assert(result.selected != SIZE_MAX);
  assert(result.reroute_iterations == 3u);
  assert(result.trial_count == 3u);
  assert(result.congestion_cells_used > 0u);
  assert(!result.plan.complete);
  assert(result.trials[0].status == ROUTER_OK);
  assert(result.trials[1].status == ROUTER_OK);
  assert(result.trials[2].status == ROUTER_OK);
  assert(result.trials[0].congested_cells == 0u);
  assert(result.trials[1].congested_cells > 0u);
  /* Search is a full rip-up: caller's original board remains unchanged. */
  assert(board.track_count == 0u);

  arena_destroy(&arena);
}

int main(void) {
  test_astar_avoids_negotiated_congestion_history();
  test_route_search_runs_bounded_ripup_iterations();

  test_two_layer_wavefront_wall();
  test_odd_nanometre_track_expansion_is_conservative();
  test_multi_net_route_plan_uses_staged_tracks();
  test_multi_terminal_route_plan_starts_with_nearest_pair();
  test_route_plan_enforces_global_expansion_budget();
  test_route_plan_continues_after_failed_net();
  test_foreign_copper_zone_is_obstacle();
  test_same_net_copper_zone_is_traversable();
  puts("Copper router tests: PASS");
  return 0;
}
