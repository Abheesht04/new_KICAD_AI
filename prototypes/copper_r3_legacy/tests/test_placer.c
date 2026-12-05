#ifdef NDEBUG
#undef NDEBUG
#endif
#include "placer.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_deterministic_first_fit(void) {
    Arena arena;
    arena_init(&arena, 8192u);
    Board board;
    memset(&board, 0, sizeof(board));
    BoardEdge edge;
    memset(&edge, 0, sizeof(edge));
    edge.kind = BOARD_EDGE_RECT;
    edge.p0 = (G2Point){0, 0};
    edge.p1 = (G2Point){5000000, 5000000};
    board.edges = &edge;
    board.edge_count = 1u;
    BoardFootprint footprint;
    memset(&footprint, 0, sizeof(footprint));
    footprint.pos = (G2Point){2000000, 2000000};
    footprint.courtyard_exact = true;
    footprint.first_court = 0u;
    footprint.court_count = 4u;
    board.footprints = &footprint;
    board.footprint_count = 1u;
    G2Point courtyard[4] = {
        {1500000, 1500000}, {2500000, 1500000},
        {2500000, 2500000}, {1500000, 2500000}
    };
    board.court_pts = courtyard;
    board.court_pt_count = 4u;

    PlacerOptions options = {1000000, 0, 0, 100u};
    PlacerResult result;
    assert(copper_place_grid(&board, &options, &arena, &result) == PLACER_OK);
    assert(result.placement_count == 1u);
    assert(result.placed_count == 1u && result.unplaced_count == 0u);
    assert(result.placements[0].placed);
    assert(result.placements[0].position.x == 500000);
    assert(result.placements[0].position.y == 500000);
    arena_destroy(&arena);
}

static void test_missing_courtyard_fails_closed(void) {
    Arena arena;
    arena_init(&arena, 4096u);
    Board board;
    memset(&board, 0, sizeof(board));
    BoardEdge edge;
    memset(&edge, 0, sizeof(edge));
    edge.kind = BOARD_EDGE_RECT;
    edge.p0 = (G2Point){0, 0};
    edge.p1 = (G2Point){5000000, 5000000};
    board.edges = &edge;
    board.edge_count = 1u;
    BoardFootprint footprint;
    memset(&footprint, 0, sizeof(footprint));
    board.footprints = &footprint;
    board.footprint_count = 1u;
    PlacerOptions options = {1000000, 0, 0, 100u};
    PlacerResult result;
    assert(copper_place_grid(&board, &options, &arena, &result) == PLACER_ERR_UNVERIFIED);
    assert(strstr(result.message, "courtyard") != NULL);
    arena_destroy(&arena);
}

int main(void) {
    test_deterministic_first_fit();
    test_missing_courtyard_fails_closed();
    puts("Copper placer tests: PASS");
    return 0;
}
