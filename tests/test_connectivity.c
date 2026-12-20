#ifdef NDEBUG
#undef NDEBUG
#endif
#include "connectivity.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void init_two_pad_board(Board *board, BoardNet *nets, BoardPad *pads,
                               BoardTrack *tracks, size_t track_count) {
  memset(board, 0, sizeof(*board));
  nets[0] = (BoardNet){1u, "VOUT"};
  board->nets = nets;
  board->net_count = 1u;
  memset(pads, 0, 2u * sizeof(*pads));
  pads[0] = (BoardPad){.type = BOARD_PAD_SMD,
                       .shape = BOARD_PAD_RECT,
                       .pos = {0, 0},
                       .rot_mdeg = 0,
                       .size = {200000, 200000},
                       .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                       .net = 1u,
                       .rotation_exact = true};
  pads[1] = (BoardPad){.type = BOARD_PAD_SMD,
                       .shape = BOARD_PAD_RECT,
                       .pos = {10000000, 0},
                       .rot_mdeg = 0,
                       .size = {200000, 200000},
                       .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                       .net = 1u,
                       .rotation_exact = true};
  board->pads = pads;
  board->pad_count = 2u;
  board->tracks = tracks;
  board->track_count = track_count;
}

static const CopperNetConnectivity *
find_result(const CopperConnectivityReport *report, uint32_t net_id) {
  for (size_t i = 0; i < report->count; ++i) {
    if (report->nets[i].net_id == net_id)
      return &report->nets[i];
  }
  return NULL;
}

static BoardArcTrack make_upper_semicircle(void) {
  return (BoardArcTrack){.start = {0, 0},
                         .mid = {5000000, 5000000},
                         .end = {10000000, 0},
                         .width = 50000,
                         .layer = BOARD_LAYER_F_CU,
                         .net = 1u};
}

static void test_arc_connects_interior_straight_track(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];

  BoardTrack crossing = {.a = {0, 3000000},
                         .b = {10000000, 3000000},
                         .width = 50000,
                         .layer = BOARD_LAYER_F_CU,
                         .net = 1u};

  init_two_pad_board(&board, nets, pads, &crossing, 1u);

  BoardArcTrack arc = make_upper_semicircle();
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL);
  assert(net->status == REPORT_PASS);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);

  arena_destroy(&arena);
}

static void test_arc_does_not_connect_to_opposite_sweep_track(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];

  BoardTrack crossing = {.a = {0, -3000000},
                         .b = {10000000, -3000000},
                         .width = 50000,
                         .layer = BOARD_LAYER_F_CU,
                         .net = 1u};

  init_two_pad_board(&board, nets, pads, &crossing, 1u);

  BoardArcTrack arc = make_upper_semicircle();
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL);
  assert(net->status == REPORT_FAIL);
  assert(strcmp(net->reason_code, "NET_HAS_ORPHAN_COPPER_ISLAND") == 0);
  assert(net->orphan_conductor_components == 1u);

  arena_destroy(&arena);
}

static void test_arc_connects_rectangular_pad_interior(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[3];

  init_two_pad_board(&board, nets, pads, NULL, 0u);

  pads[2] = (BoardPad){.type = BOARD_PAD_SMD,
                       .shape = BOARD_PAD_RECT,
                       .pos = {5000000, 5000000},
                       .rot_mdeg = 0,
                       .size = {10000000, 2000000},
                       .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                       .net = 1u,
                       .rotation_exact = true};
  board.pad_count = 3u;

  BoardArcTrack arc = make_upper_semicircle();
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL);
  assert(net->status == REPORT_PASS);
  assert(net->pad_count == 3u);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);

  arena_destroy(&arena);
}

static void set_circle_pad(BoardPad *pad, G2Point position) {
  assert(pad != NULL);
  *pad = (BoardPad){.type = BOARD_PAD_SMD,
                    .shape = BOARD_PAD_CIRCLE,
                    .pos = position,
                    .rot_mdeg = 0,
                    .size = {200000, 200000},
                    .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                    .net = 1u,
                    .rotation_exact = true};
}

static void test_arc_arc_exact_interior_crossing_connects_net(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[4];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  set_circle_pad(&pads[0], (G2Point){5000000, 0});
  set_circle_pad(&pads[1], (G2Point){0, 5000000});
  set_circle_pad(&pads[2], (G2Point){3000000, 0});
  set_circle_pad(&pads[3], (G2Point){8000000, 5000000});
  board.pad_count = 4u;

  BoardArcTrack arcs[2] = {
      {.start = {5000000, 0},
       .mid = {3000000, 4000000},
       .end = {0, 5000000},
       .width = 100000,
       .layer = BOARD_LAYER_F_CU,
       .net = 1u},
      {.start = {3000000, 0},
       .mid = {5000000, 4000000},
       .end = {8000000, 5000000},
       .width = 100000,
       .layer = BOARD_LAYER_F_CU,
       .net = 1u}};
  board.arc_tracks = arcs;
  board.arc_track_count = 2u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(
             &board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL);
  assert(net->status == REPORT_PASS);
  assert(net->pad_count == 4u);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);
  assert(net->unsupported_objects == 0u);

  arena_destroy(&arena);
}

static void test_fractional_arc_arc_crossing_connects_net(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[4];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  set_circle_pad(&pads[0], (G2Point){5000000, 0});
  set_circle_pad(&pads[1], (G2Point){-5000000, 0});
  set_circle_pad(&pads[2], (G2Point){2000000, 0});
  set_circle_pad(&pads[3], (G2Point){12000000, 0});
  board.pad_count = 4u;

  BoardArcTrack arcs[2] = {
      {.start = {5000000, 0},
       .mid = {0, 5000000},
       .end = {-5000000, 0},
       .width = 50000,
       .layer = BOARD_LAYER_F_CU,
       .net = 1u},
      {.start = {2000000, 0},
       .mid = {7000000, 5000000},
       .end = {12000000, 0},
       .width = 50000,
       .layer = BOARD_LAYER_F_CU,
       .net = 1u}};
  board.arc_tracks = arcs;
  board.arc_track_count = 2u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(
             &board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL);
  assert(net->status == REPORT_PASS);
  assert(net->pad_count == 4u);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);
  assert(net->unsupported_objects == 0u);

  arena_destroy(&arena);
}


static void test_custom_pad_primitives_connect_to_anchor_and_track(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[3];
  BoardTrack track = {
      .a = {100000, 0}, .b = {9900000, 0}, .width = 200000,
      .layer = BOARD_LAYER_F_CU, .net = 1u};
  init_two_pad_board(&board, nets, pads, &track, 1u);

  BoardPadPrimitive primitive;
  memset(&primitive, 0, sizeof(primitive));
  primitive.geometry_valid = true;
  primitive.shape.kind = G2_SHAPE_CAPSULE;
  primitive.shape.as.capsule = (G2Capsule){
      .a = {5000000, 1800000},
      .b = {5000000, 50000},
      .radius = 100000};

  pads[2] = (BoardPad){
      .type = BOARD_PAD_SMD,
      .shape = BOARD_PAD_CUSTOM,
      .pos = {5000000, 2000000},
      .rot_mdeg = 0,
      .size = {400000, 400000},
      .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
      .net = 1u,
      .rotation_exact = true,
      .custom_anchor_shape = BOARD_PAD_RECT,
      .custom_primitives = &primitive,
      .custom_primitive_count = 1u,
      .custom_geometry_complete = true};
  board.pad_count = 3u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(
      &board, NULL, &arena, NULL, &result) == COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL && net->status == REPORT_PASS);
  assert(net->pad_count == 3u);
  assert(net->pad_components == 1u);
  assert(net->orphan_conductor_components == 0u);
  assert(net->unsupported_objects == 0u);
  arena_destroy(&arena);
}

static void test_incomplete_custom_pad_remains_unverified(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[3];
  init_two_pad_board(&board, nets, pads, NULL, 0u);
  pads[2] = (BoardPad){
      .type = BOARD_PAD_SMD,
      .shape = BOARD_PAD_CUSTOM,
      .pos = {5000000, 5000000},
      .size = {1000000, 1000000},
      .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
      .net = 1u,
      .rotation_exact = true,
      .custom_anchor_shape = BOARD_PAD_RECT,
      .custom_geometry_complete = false};
  board.pad_count = 3u;
  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(
      &board, NULL, &arena, NULL, &result) == COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_UNVERIFIED);
  assert(strcmp(net->reason_code, "MODEL_INCOMPLETE_CUSTOM_PAD") == 0);
  arena_destroy(&arena);
}

static void test_non_cardinal_trapezoid_remains_unverified(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[3];
  init_two_pad_board(&board, nets, pads, NULL, 0u);
  pads[2] = (BoardPad){
      .type = BOARD_PAD_SMD,
      .shape = BOARD_PAD_TRAPEZOID,
      .pos = {5000000, 5000000},
      .rot_mdeg = 45000,
      .size = {2000000, 1500000},
      .trapezoid_delta = {200000, 0},
      .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
      .net = 1u,
      .rotation_exact = false};
  board.pad_count = 3u;
  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(
      &board, NULL, &arena, NULL, &result) == COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL);
  assert(net->status == REPORT_UNVERIFIED);
  assert(strcmp(net->reason_code, "MODEL_INCOMPLETE_PAD_GEOMETRY") == 0);
  arena_destroy(&arena);
}

static void test_arc_connects_roundrect_pad_interior(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[3];
  init_two_pad_board(&board, nets, pads, NULL, 0u);
  pads[2] = (BoardPad){
      .type = BOARD_PAD_SMD,
      .shape = BOARD_PAD_ROUNDRECT,
      .pos = {5000000, 5000000},
      .rot_mdeg = 0,
      .size = {2000000, 2000000},
      .roundrect_ratio_ppm = 250000,
      .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
      .net = 1u,
      .rotation_exact = true};
  board.pad_count = 3u;
  BoardArcTrack arc = make_upper_semicircle();
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;
  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_PASS);
  assert(net->pad_count == 3u && net->pad_components == 1u);
  arena_destroy(&arena);
}

static void test_arc_does_not_connect_to_roundrect_in_opposite_sweep(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[3];
  init_two_pad_board(&board, nets, pads, NULL, 0u);
  pads[2] = (BoardPad){
      .type = BOARD_PAD_SMD,
      .shape = BOARD_PAD_ROUNDRECT,
      .pos = {5000000, -4000000},
      .rot_mdeg = 0,
      .size = {2000000, 2000000},
      .roundrect_ratio_ppm = 250000,
      .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
      .net = 1u,
      .rotation_exact = true};
  board.pad_count = 3u;
  BoardArcTrack arc = make_upper_semicircle();
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;
  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  fprintf(stderr, "roundrect-negative: status=%d reason=%s components=%zu pad_components=%zu unsupported=%zu\n",
          net ? (int)net->status : -1, net ? net->reason_code : "missing",
          net ? net->connected_components : 0u,
          net ? net->pad_components : 0u,
          net ? net->unsupported_objects : 0u);
  assert(net && net->status == REPORT_FAIL);
  assert(strcmp(net->reason_code, "NET_HAS_MULTIPLE_COPPER_ISLANDS") == 0);
  assert(net->pad_components == 2u);
  assert(net->unsupported_objects == 0u);
  arena_destroy(&arena);
}

static void test_arc_does_not_connect_to_distant_roundrect(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[3];
  init_two_pad_board(&board, nets, pads, NULL, 0u);
  pads[2] = (BoardPad){
      .type = BOARD_PAD_SMD,
      .shape = BOARD_PAD_ROUNDRECT,
      .pos = {5000000, -10000000},
      .rot_mdeg = 0,
      .size = {2000000, 2000000},
      .roundrect_ratio_ppm = 250000,
      .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
      .net = 1u,
      .rotation_exact = true};
  board.pad_count = 3u;
  BoardArcTrack arc = make_upper_semicircle();
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;
  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(
      &board, NULL, &arena, NULL, &result) == COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL);
  assert(net->status == REPORT_FAIL);
  assert(strcmp(net->reason_code, "NET_HAS_MULTIPLE_COPPER_ISLANDS") == 0);
  arena_destroy(&arena);
}

static void test_unrouted_net_fails(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  CopperReport findings;
  report_init(&findings, &arena, 8u);

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, &findings,
                                     &result) == COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL);
  assert(net->status == REPORT_FAIL);
  assert(net->reason_code &&
         strcmp(net->reason_code, "NET_HAS_MULTIPLE_COPPER_ISLANDS") == 0);
  assert(net->pad_count == 2u && net->pad_components == 2u);
  assert(findings.count == 1u && findings.findings[0].status == REPORT_FAIL);
  assert(findings.findings[0].reason_code != NULL);
  assert(findings.findings[0].detail != NULL);
  assert(strstr(findings.findings[0].detail, "pad_components=2") != NULL);

  arena_destroy(&arena);
}

static void test_routed_net_passes(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  BoardTrack tracks[1] = {{.a = {100000, 0},
                           .b = {9900000, 0},
                           .width = 50000,
                           .layer = BOARD_LAYER_F_CU,
                           .net = 1u}};
  init_two_pad_board(&board, nets, pads, tracks, 1u);

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL && net->status == REPORT_PASS);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);

  arena_destroy(&arena);
}

static void test_single_endpoint_policy(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net_record = {7u, "TP1"};
  BoardPad pad = {.type = BOARD_PAD_SMD,
                  .shape = BOARD_PAD_CIRCLE,
                  .pos = {0, 0},
                  .size = {200000, 200000},
                  .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                  .net = 7u,
                  .rotation_exact = true};
  board.nets = &net_record;
  board.net_count = 1u;
  board.pads = &pad;
  board.pad_count = 1u;

  CopperNetConnectivityPolicy policy = {7u, COPPER_NET_PURPOSE_TEST_POINT};
  CopperConnectivityOptions options = {&policy, 1u};
  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, &options, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *found = find_result(&result, 7u);
  assert(found && found->status == REPORT_PASS);
  assert(strcmp(found->reason_code, "SINGLE_ENDPOINT_TEST_POINT_ALLOWED") == 0);
  assert(result.warning_count == 1u);
  arena_destroy(&arena);

  arena_init(&arena, 65536u);
  memset(&result, 0, sizeof(result));
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);
  found = find_result(&result, 7u);
  assert(found && found->status == REPORT_UNVERIFIED);
  assert(strcmp(found->reason_code, "SINGLE_ENDPOINT_PURPOSE_UNSPECIFIED") ==
         0);
  arena_destroy(&arena);

  arena_init(&arena, 65536u);
  policy.purpose = COPPER_NET_PURPOSE_FUNCTIONAL;
  assert(copper_connectivity_analyze(&board, &options, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);
  found = find_result(&result, 7u);
  assert(found && found->status == REPORT_FAIL);
  assert(strcmp(found->reason_code,
                "SINGLE_ENDPOINT_FORBIDDEN_FOR_FUNCTIONAL_NET") == 0);
  arena_destroy(&arena);
}

static void test_trapezoid_pad_extension_connects_adjacent_pad(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net_record = {21u, "TRAPEZOID_NET"};
  BoardPad pads[2] = {{.type = BOARD_PAD_SMD,
                       .shape = BOARD_PAD_TRAPEZOID,
                       .pos = {0, 0},
                       .size = {2000000, 2000000},
                       .trapezoid_delta = {500000, 0},
                       .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                       .net = 21u,
                       .rotation_exact = true},
                      {.type = BOARD_PAD_SMD,
                       .shape = BOARD_PAD_CIRCLE,
                       .pos = {-900000, 1400000},
                       .size = {200000, 200000},
                       .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                       .net = 21u,
                       .rotation_exact = true}};
  board.nets = &net_record;
  board.net_count = 1u;
  board.pads = pads;
  board.pad_count = 2u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 21u);
  assert(net != NULL);
  assert(net->status == REPORT_PASS);
  assert(net->unsupported_objects == 0u);
  assert(net->pad_components == 1u);

  arena_destroy(&arena);
}

static void test_trapezoid_y_delta_extension_connects_adjacent_pad(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net_record = {22u, "TRAPEZOID_Y_NET"};
  BoardPad pads[2] = {{.type = BOARD_PAD_SMD,
                       .shape = BOARD_PAD_TRAPEZOID,
                       .pos = {0, 0},
                       .size = {2000000, 2000000},
                       .trapezoid_delta = {0, 500000},
                       .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                       .net = 22u,
                       .rotation_exact = true},
                      {.type = BOARD_PAD_SMD,
                       .shape = BOARD_PAD_CIRCLE,
                       .pos = {-1400000, 900000},
                       .size = {200000, 200000},
                       .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                       .net = 22u,
                       .rotation_exact = true}};
  board.nets = &net_record;
  board.net_count = 1u;
  board.pads = pads;
  board.pad_count = 2u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 22u);
  assert(net != NULL);
  assert(net->status == REPORT_PASS);
  assert(net->unsupported_objects == 0u);
  assert(net->pad_components == 1u);

  arena_destroy(&arena);
}

static void test_unsupported_zone_blocks_pass(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  BoardTrack tracks[1] = {{.a = {100000, 0},
                           .b = {9900000, 0},
                           .width = 50000,
                           .layer = BOARD_LAYER_F_CU,
                           .net = 1u}};
  init_two_pad_board(&board, nets, pads, tracks, 1u);

  BoardZone zone;
  memset(&zone, 0, sizeof(zone));
  zone.net = 1u;
  zone.layer = BOARD_LAYER_F_CU;
  zone.layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  board.zones = &zone;
  board.zone_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_UNVERIFIED);
  assert(strcmp(net->reason_code, "MODEL_UNFILLED_ZONE") == 0);

  arena_destroy(&arena);
}


static void test_filled_zone_connects_two_pads(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  static const G2Point vertices[] = {
      {-200000, -200000}, {10200000, -200000},
      {10200000, 200000}, {-200000, 200000}};
  BoardZoneFill fill = {
      .layer = BOARD_LAYER_F_CU,
      .polygon = {.vertices = vertices, .count = 4u},
      .island = false,
      .geometry_valid = true};
  BoardZone zone;
  memset(&zone, 0, sizeof(zone));
  zone.net = 1u;
  zone.layer = BOARD_LAYER_F_CU;
  zone.layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  zone.filled_polygons = &fill;
  zone.filled_polygon_count = 1u;
  board.zones = &zone;
  board.zone_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL && net->status == REPORT_PASS);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);
  assert(net->unsupported_objects == 0u);
  arena_destroy(&arena);
}

static void test_arc_connects_to_filled_zone_interior(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  BoardArcTrack arc = {
      .start = {0, 0},
      .mid = {5000000, 5000000},
      .end = {10000000, 0},
      .width = 50000,
      .layer = BOARD_LAYER_F_CU,
      .net = 1u};
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;

  /* The first zone vertex is the exact interior arc point (2 mm, 4 mm)
   * on the circle centred at (5 mm, 0) with radius 5 mm. */
  static const G2Point vertices[] = {
      {2000000, 4000000}, {2100000, 3900000},
      {2200000, 4000000}, {2100000, 4100000}};
  BoardZoneFill fill = {
      .layer = BOARD_LAYER_F_CU,
      .polygon = {.vertices = vertices, .count = 4u},
      .geometry_valid = true};
  BoardZone zone;
  memset(&zone, 0, sizeof(zone));
  zone.net = 1u;
  zone.layer = BOARD_LAYER_F_CU;
  zone.layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
  zone.filled_polygons = &fill;
  zone.filled_polygon_count = 1u;
  board.zones = &zone;
  board.zone_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(
      &board, NULL, &arena, NULL, &result) == COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_PASS);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);
  assert(net->unsupported_objects == 0u);
  arena_destroy(&arena);
}

static void test_disconnected_filled_zone_islands_fail(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  static const G2Point left_vertices[] = {
      {-200000, -200000}, {200000, -200000},
      {200000, 200000}, {-200000, 200000}};
  static const G2Point right_vertices[] = {
      {9800000, -200000}, {10200000, -200000},
      {10200000, 200000}, {9800000, 200000}};
  BoardZoneFill fills[2] = {
      {.layer = BOARD_LAYER_F_CU,
       .polygon = {.vertices = left_vertices, .count = 4u},
       .geometry_valid = true},
      {.layer = BOARD_LAYER_F_CU,
       .polygon = {.vertices = right_vertices, .count = 4u},
       .island = true,
       .geometry_valid = true}};
  BoardZone zone;
  memset(&zone, 0, sizeof(zone));
  zone.net = 1u;
  zone.filled_polygons = fills;
  zone.filled_polygon_count = 2u;
  board.zones = &zone;
  board.zone_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL && net->status == REPORT_FAIL);
  assert(strcmp(net->reason_code, "NET_HAS_MULTIPLE_COPPER_ISLANDS") == 0);
  assert(net->pad_components == 2u);
  arena_destroy(&arena);
}

static void test_zone_fill_on_other_layer_does_not_connect(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  static const G2Point vertices[] = {
      {-200000, -200000}, {10200000, -200000},
      {10200000, 200000}, {-200000, 200000}};
  BoardZoneFill fill = {
      .layer = BOARD_LAYER_B_CU,
      .polygon = {.vertices = vertices, .count = 4u},
      .geometry_valid = true};
  BoardZone zone;
  memset(&zone, 0, sizeof(zone));
  zone.net = 1u;
  zone.filled_polygons = &fill;
  zone.filled_polygon_count = 1u;
  board.zones = &zone;
  board.zone_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);
  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net != NULL && net->status == REPORT_FAIL);
  assert(net->pad_components == 2u);
  arena_destroy(&arena);
}

static void test_orphan_copper_island_fails(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  BoardTrack tracks[2] = {
      {{100000, 0}, {9900000, 0}, 50000, BOARD_LAYER_F_CU, 1u, false, NULL},
      {{15000000, 0}, {16000000, 0}, 50000, BOARD_LAYER_F_CU, 1u, false, NULL}};
  init_two_pad_board(&board, nets, pads, tracks, 2u);

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_FAIL);
  assert(strcmp(net->reason_code, "NET_HAS_ORPHAN_COPPER_ISLAND") == 0);
  assert(net->orphan_conductor_components == 1u);

  arena_destroy(&arena);
}

static void test_plated_via_connects_front_and_back_layers(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  BoardTrack tracks[2] = {
      {{100000, 0}, {4750000, 0}, 50000, BOARD_LAYER_F_CU, 1u, false, NULL},
      {{5250000, 0}, {9900000, 0}, 50000, BOARD_LAYER_B_CU, 1u, false, NULL}};
  init_two_pad_board(&board, nets, pads, tracks, 2u);
  pads[1].layers = BOARD_LAYER_BIT(BOARD_LAYER_B_CU);

  BoardVia via = {.pos = {5000000, 0},
                  .size = 500000,
                  .drill = 250000,
                  .from = BOARD_LAYER_F_CU,
                  .to = BOARD_LAYER_B_CU,
                  .net = 1u,
                  .plated = true,
                  .type = BOARD_VIA_THROUGH};
  board.vias = &via;
  board.via_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_PASS);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);

  arena_destroy(&arena);
}

static void test_singleton_test_point_does_not_hide_orphan_copper(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net_record = {11u, "TP_ORPHAN"};
  BoardPad pad = {.type = BOARD_PAD_SMD,
                  .shape = BOARD_PAD_CIRCLE,
                  .pos = {0, 0},
                  .size = {200000, 200000},
                  .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                  .net = 11u,
                  .rotation_exact = true};
  BoardTrack orphan = {.a = {5000000, 0},
                       .b = {6000000, 0},
                       .width = 50000,
                       .layer = BOARD_LAYER_F_CU,
                       .net = 11u};
  board.nets = &net_record;
  board.net_count = 1u;
  board.pads = &pad;
  board.pad_count = 1u;
  board.tracks = &orphan;
  board.track_count = 1u;

  CopperNetConnectivityPolicy policy = {11u, COPPER_NET_PURPOSE_TEST_POINT};
  CopperConnectivityOptions options = {&policy, 1u};
  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, &options, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 11u);
  assert(net && net->status == REPORT_FAIL);
  assert(strcmp(net->reason_code, "NET_HAS_ORPHAN_COPPER_ISLAND") == 0);
  assert(net->orphan_conductor_components == 1u);

  arena_destroy(&arena);
}

static void test_arc_track_connects_at_endpoint_caps(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  BoardArcTrack arc = {.start = {100000, 0},
                       .mid = {5000000, 4900000},
                       .end = {9900000, 0},
                       .width = 50000,
                       .layer = BOARD_LAYER_F_CU,
                       .net = 1u};
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_PASS);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);

  arena_destroy(&arena);
}

static void test_arc_track_connects_to_circular_pad_interior(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  pads[1].shape = BOARD_PAD_CIRCLE;
  pads[1].pos = (G2Point){5000000, 4900000};
  pads[1].size = (G2Point){200000, 200000};

  BoardArcTrack arc = {.start = {100000, 0},
                       .mid = {5000000, 4900000},
                       .end = {9900000, 0},
                       .width = 50000,
                       .layer = BOARD_LAYER_F_CU,
                       .net = 1u};
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_PASS);
  assert(net->pad_components == 1u);

  arena_destroy(&arena);
}

static void test_arc_interior_contact_to_track_connects(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];

  BoardTrack crossing = {.a = {4800000, 4900000},
                         .b = {5200000, 4900000},
                         .width = 50000,
                         .layer = BOARD_LAYER_F_CU,
                         .net = 1u};
  init_two_pad_board(&board, nets, pads, &crossing, 1u);

  BoardArcTrack arc = {.start = {100000, 0},
                       .mid = {5000000, 4900000},
                       .end = {9900000, 0},
                       .width = 50000,
                       .layer = BOARD_LAYER_F_CU,
                       .net = 1u};
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_PASS);
  assert(strcmp(net->reason_code, "NET_CONNECTED") == 0);
  assert(net->unsupported_objects == 0u);
  assert(net->pad_components == 1u);
  assert(net->connected_components == 1u);
  assert(net->orphan_conductor_components == 0u);

  arena_destroy(&arena);
}

static void test_fractional_center_arc_remains_unverified(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  BoardNet nets[1];
  BoardPad pads[2];
  init_two_pad_board(&board, nets, pads, NULL, 0u);

  BoardArcTrack arc = {.start = {1, 0},
                       .mid = {1, 1},
                       .end = {0, 1},
                       .width = 2,
                       .layer = BOARD_LAYER_F_CU,
                       .net = 1u};
  board.arc_tracks = &arc;
  board.arc_track_count = 1u;

  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 1u);
  assert(net && net->status == REPORT_UNVERIFIED);
  assert(strcmp(net->reason_code, "MODEL_UNSUPPORTED_ARC_CIRCUMCENTER") == 0);

  arena_destroy(&arena);
}

static void test_unknown_net_object_is_invalid_input(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet nets[1] = {{1u, "KNOWN"}};
  BoardPad pad = {.type = BOARD_PAD_SMD,
                  .shape = BOARD_PAD_CIRCLE,
                  .pos = {0, 0},
                  .size = {200000, 200000},
                  .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                  .net = 1u,
                  .rotation_exact = true};
  BoardTrack track = {.a = {5000000, 0},
                      .b = {6000000, 0},
                      .width = 50000,
                      .layer = BOARD_LAYER_F_CU,
                      .net = 99u};
  board.nets = nets;
  board.net_count = 1u;
  board.pads = &pad;
  board.pad_count = 1u;
  board.tracks = &track;
  board.track_count = 1u;

  CopperConnectivityReport result;
  CopperReport findings;
  report_init(&findings, &arena, 8u);
  assert(copper_connectivity_analyze(&board, NULL, &arena, &findings,
                                     &result) == COPPER_CONNECTIVITY_OK);

  assert(result.unknown_net_object_count == 1u);
  assert(result.invalid_input_count == 1u);
  assert(findings.count == 2u);
  assert(findings.findings[1].status == REPORT_INVALID_INPUT);
  assert(strcmp(findings.findings[1].reason_code,
                "OBJECT_REFERENCES_UNKNOWN_NET") == 0);

  arena_destroy(&arena);
}

static void test_roundrect_ratio_uses_overflow_safe_integer_math(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  Board board;
  memset(&board, 0, sizeof(board));
  BoardNet net_record = {9u, "LARGE_PAD"};
  BoardPad pad = {
      .type = BOARD_PAD_SMD,
      .shape = BOARD_PAD_ROUNDRECT,
      .pos = {0, 0},
      .size = {INT64_C(4000000000000000000), INT64_C(4000000000000000000)},
      .roundrect_ratio_ppm = 250000,
      .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
      .net = 9u,
      .rotation_exact = true};
  board.nets = &net_record;
  board.net_count = 1u;
  board.pads = &pad;
  board.pad_count = 1u;

  CopperNetConnectivityPolicy policy = {9u, COPPER_NET_PURPOSE_TEST_POINT};
  CopperConnectivityOptions options = {&policy, 1u};
  CopperConnectivityReport result;
  assert(copper_connectivity_analyze(&board, &options, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_OK);

  const CopperNetConnectivity *net = find_result(&result, 9u);
  assert(net != NULL);
  assert(net->status == REPORT_PASS);
  assert(net->unsupported_objects == 0u);

  arena_destroy(&arena);
}

static void test_invalid_board_storage_and_conflicting_policy(void) {
  Arena arena;
  arena_init(&arena, 65536u);

  CopperConnectivityReport result;
  Board board;
  memset(&board, 0, sizeof(board));
  board.pad_count = 1u;
  assert(copper_connectivity_analyze(&board, NULL, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_ERR_ARGUMENT);
  arena_destroy(&arena);

  arena_init(&arena, 65536u);
  BoardNet net_record = {7u, "TP1"};
  BoardPad pad = {.type = BOARD_PAD_SMD,
                  .shape = BOARD_PAD_CIRCLE,
                  .pos = {0, 0},
                  .size = {200000, 200000},
                  .layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU),
                  .net = 7u,
                  .rotation_exact = true};
  memset(&board, 0, sizeof(board));
  board.nets = &net_record;
  board.net_count = 1u;
  board.pads = &pad;
  board.pad_count = 1u;

  CopperNetConnectivityPolicy policies[2] = {
      {7u, COPPER_NET_PURPOSE_TEST_POINT}, {7u, COPPER_NET_PURPOSE_FUNCTIONAL}};
  CopperConnectivityOptions options = {policies, 2u};
  assert(copper_connectivity_analyze(&board, &options, &arena, NULL, &result) ==
         COPPER_CONNECTIVITY_ERR_ARGUMENT);
  arena_destroy(&arena);
}

int main(void) {
  test_arc_connects_interior_straight_track();
  test_arc_does_not_connect_to_opposite_sweep_track();
  test_arc_connects_rectangular_pad_interior();
  test_custom_pad_primitives_connect_to_anchor_and_track();
  test_incomplete_custom_pad_remains_unverified();
  test_non_cardinal_trapezoid_remains_unverified();
  test_arc_connects_roundrect_pad_interior();
  test_arc_does_not_connect_to_roundrect_in_opposite_sweep();
  test_arc_does_not_connect_to_distant_roundrect();
  test_unrouted_net_fails();
  test_routed_net_passes();
  test_trapezoid_pad_extension_connects_adjacent_pad();
  test_trapezoid_y_delta_extension_connects_adjacent_pad();
  test_single_endpoint_policy();
  test_unsupported_zone_blocks_pass();
  test_filled_zone_connects_two_pads();
  test_arc_connects_to_filled_zone_interior();
  test_disconnected_filled_zone_islands_fail();
  test_zone_fill_on_other_layer_does_not_connect();
  test_orphan_copper_island_fails();
  test_plated_via_connects_front_and_back_layers();
  test_singleton_test_point_does_not_hide_orphan_copper();
  test_arc_track_connects_at_endpoint_caps();
  test_arc_track_connects_to_circular_pad_interior();
  test_arc_interior_contact_to_track_connects();
  test_fractional_center_arc_remains_unverified();
  test_arc_arc_exact_interior_crossing_connects_net();
  test_fractional_arc_arc_crossing_connects_net();
  test_unknown_net_object_is_invalid_input();
  test_invalid_board_storage_and_conflicting_policy();
  test_roundrect_ratio_uses_overflow_safe_integer_math();
  puts("Copper connectivity tests: PASS");
  return 0;
}
