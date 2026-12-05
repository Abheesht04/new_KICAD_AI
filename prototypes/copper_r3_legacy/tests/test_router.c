#ifdef NDEBUG
#undef NDEBUG
#endif
#include "router.h"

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
        if (result.points[i].y <= 4) used_clearance_detour = true;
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
    RouterStatus status = copper_route_plan(
        &board, &connection, 1u, &options, &arena, &result);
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
    RouterStatus status = copper_route_plan(
        &board, &connection, 1u, &options, &arena, &result);
    assert(status == ROUTER_ERR_LIMIT);
    assert(!result.complete);
    assert(result.branch_count == 1u);
    assert(result.branches[0].route.status == ROUTER_ERR_LIMIT);
    assert(result.expanded_nodes_total == 1u);
    arena_destroy(&arena);
}

int main(void) {
    test_odd_nanometre_track_expansion_is_conservative();
    test_multi_net_route_plan_uses_staged_tracks();
    test_route_plan_enforces_global_expansion_budget();
    puts("Copper router tests: PASS");
    return 0;
}
