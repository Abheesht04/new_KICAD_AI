#ifdef NDEBUG
#undef NDEBUG
#endif
#include "board.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_arc_from_three_points_exact_center_and_direction(void) {
  G2Arc arc;

  assert(g2_arc_from_three_points((G2Point){10000000, 0},
                                  (G2Point){0, 10000000},
                                  (G2Point){-10000000, 0}, &arc) == G2_OK);

  assert(arc.center.x == 0);
  assert(arc.center.y == 0);
  assert(arc.direction == G2_ARC_CCW);
  assert(!arc.full_circle);
  assert(g2_arc_validate(arc) == G2_OK);

  assert(g2_arc_from_three_points((G2Point){10000000, 0},
                                  (G2Point){0, -10000000},
                                  (G2Point){-10000000, 0}, &arc) == G2_OK);

  assert(arc.center.x == 0);
  assert(arc.center.y == 0);
  assert(arc.direction == G2_ARC_CW);
  assert(g2_arc_validate(arc) == G2_OK);
}

static void test_arc_from_three_points_rejects_unsupported_geometry(void) {
  G2Arc arc;

  /* Collinear points cannot define a circular arc. */
  assert(g2_arc_from_three_points((G2Point){0, 0}, (G2Point){100, 0},
                                  (G2Point){200, 0},
                                  &arc) == G2_ERR_INVALID_GEOMETRY);

  /* This circle has a half-nanometre centre. */
  assert(g2_arc_from_three_points((G2Point){1, 0}, (G2Point){1, 1},
                                  (G2Point){0, 1}, &arc) == G2_ERR_UNSUPPORTED);

  /* Repeated points are invalid. */
  assert(g2_arc_from_three_points((G2Point){0, 0}, (G2Point){0, 0},
                                  (G2Point){100, 100},
                                  &arc) == G2_ERR_INVALID_GEOMETRY);
}

static void test_odd_dimension_pad_aabb_rounds_outward(void) {
  BoardPad pad;
  memset(&pad, 0, sizeof(pad));
  pad.pos = (G2Point){100, 200};
  pad.size = (G2Point){101, 201};
  G2Aabb box;
  assert(board_pad_aabb(&pad, &box) == BOARD_OK);
  assert(box.min.x == 49 && box.max.x == 151);
  assert(box.min.y == 99 && box.max.y == 301);

  pad.rot_mdeg = 90000;
  assert(board_pad_aabb(&pad, &box) == BOARD_OK);
  assert(box.min.x == -1 && box.max.x == 201);
  assert(box.min.y == 149 && box.max.y == 251);
}

static void test_trapezoid_aabb_includes_rect_delta(void) {
  BoardPad pad;
  memset(&pad, 0, sizeof(pad));
  pad.shape = BOARD_PAD_TRAPEZOID;
  pad.pos = (G2Point){0, 0};
  pad.size = (G2Point){2000000, 2000000};
  pad.trapezoid_delta = (G2Point){500000, 0};
  G2Aabb box;
  assert(board_pad_aabb(&pad, &box) == BOARD_OK);
  assert(box.min.x == -1000000 && box.max.x == 1000000);
  assert(box.min.y == -1500000 && box.max.y == 1500000);

  pad.rot_mdeg = 90000;
  assert(board_pad_aabb(&pad, &box) == BOARD_OK);
  assert(box.min.x == -1500000 && box.max.x == 1500000);
  assert(box.min.y == -1000000 && box.max.y == 1000000);

  pad.rot_mdeg = 0;
  pad.trapezoid_delta = (G2Point){0, 500000};
  assert(board_pad_aabb(&pad, &box) == BOARD_OK);
  assert(box.min.x == -1500000 && box.max.x == 1500000);
  assert(box.min.y == -1000000 && box.max.y == 1000000);

  pad.trapezoid_delta.x = 1000000; /* Degenerates to a triangle. */
  assert(board_pad_aabb(&pad, &box) == BOARD_ERR_INVALID);
  pad.trapezoid_delta.y = 1000; /* Both axes cannot be nonzero. */
  assert(board_pad_aabb(&pad, &box) == BOARD_ERR_INVALID);
}

static void test_board_validate_rejects_degenerate_trapezoid(void) {
  Board board;
  BoardFootprint footprint;
  BoardPad pad;
  BoardDiag diag;
  memset(&board, 0, sizeof(board));
  memset(&footprint, 0, sizeof(footprint));
  memset(&pad, 0, sizeof(pad));
  memset(&diag, 0, sizeof(diag));
  pad.footprint = 0u;
  pad.shape = BOARD_PAD_TRAPEZOID;
  pad.size = (G2Point){2000000, 2000000};
  pad.trapezoid_delta = (G2Point){1000000, 0};
  board.footprints = &footprint;
  board.footprint_count = 1u;
  board.pads = &pad;
  board.pad_count = 1u;
  assert(board_validate(&board, &diag) == BOARD_ERR_INVALID);
  assert(strstr(diag.message, "invalid rect_delta") != NULL);
}

static void test_odd_edge_width_bounds_round_outward(void) {
  Board board;
  memset(&board, 0, sizeof(board));
  BoardEdge edge;
  memset(&edge, 0, sizeof(edge));
  edge.kind = BOARD_EDGE_LINE;
  edge.p0 = (G2Point){100, 200};
  edge.p1 = (G2Point){1000, 2000};
  edge.width = 1;
  board.edges = &edge;
  board.edge_count = 1u;
  G2Aabb box;
  assert(board_bounds(&board, &box) == BOARD_OK);
  assert(box.min.x == 99 && box.max.x == 1001);
  assert(box.min.y == 199 && box.max.y == 2001);
}

static void test_kicad_footprint_at_marks_placed(void) {
#ifndef COPPER_TEST_SOURCE_DIR
#error COPPER_TEST_SOURCE_DIR must be defined
#endif

  char path[1024];

  int n = snprintf(path, sizeof(path),
                   "%s/tests/fixtures/geometry/trapezoid_pad.kicad_pcb",
                   COPPER_TEST_SOURCE_DIR);

  assert(n > 0 && (size_t)n < sizeof(path));

  Arena arena;
  arena_init(&arena, 1024u * 1024u);

  Board board;
  BoardDiag diag;

  assert(board_load_kicad(path, &arena, &board, &diag) == BOARD_OK);

  assert(board.footprint_count > 0u);

  for (size_t i = 0; i < board.footprint_count; ++i)
    assert(board.footprints[i].placed);

  arena_destroy(&arena);
}

static void test_kicad_rect_delta_is_retained(void) {
#ifndef COPPER_TEST_SOURCE_DIR
#error COPPER_TEST_SOURCE_DIR must be defined for board geometry tests
#endif
  char path[1024];
  int n = snprintf(path, sizeof(path),
                   "%s/tests/fixtures/geometry/trapezoid_pad.kicad_pcb",
                   COPPER_TEST_SOURCE_DIR);
  assert(n > 0 && (size_t)n < sizeof(path));
  Arena arena;
  arena_init(&arena, 1024u * 1024u);
  Board board;
  BoardDiag diag;
  assert(board_load_kicad(path, &arena, &board, &diag) == BOARD_OK);
  bool found = false;
  for (size_t i = 0; i < board.pad_count; ++i) {
    if (board.pads[i].shape == BOARD_PAD_TRAPEZOID) {
      assert(board.pads[i].trapezoid_delta.x == 400000);
      assert(board.pads[i].trapezoid_delta.y == 0);
      G2Aabb bounds;
      assert(board_pad_aabb(&board.pads[i], &bounds) == BOARD_OK);
      found = true;
      break;
    }
  }
  assert(found);
  assert(board_validate(&board, &diag) == BOARD_OK);
  arena_destroy(&arena);
}

static void test_kicad_zone_fill_polygons_are_loaded(void) {
#ifndef COPPER_TEST_SOURCE_DIR
#error COPPER_TEST_SOURCE_DIR must be defined for board geometry tests
#endif
  char path[1024];
  int n = snprintf(path, sizeof(path),
                   "%s/tests/fixtures/geometry/filled_zone.kicad_pcb",
                   COPPER_TEST_SOURCE_DIR);
  assert(n > 0 && (size_t)n < sizeof(path));

  Arena arena;
  arena_init(&arena, 1024u * 1024u);

  Board board;
  BoardDiag diag;
  assert(board_load_kicad(path, &arena, &board, &diag) == BOARD_OK);
  assert(board.zone_count == 1u);

  const BoardZone *zone = &board.zones[0];
  assert(zone->net == 1u);
  assert(zone->filled_polygon_count == 2u);
  assert(zone->filled_polygons != NULL);

  const BoardZoneFill *front = &zone->filled_polygons[0];
  assert(front->geometry_valid);
  assert(front->island);
  assert(front->layer == BOARD_LAYER_F_CU);
  assert(front->polygon.count == 4u);
  assert(g2_polygon_validate(front->polygon) == G2_OK);

  const BoardZoneFill *back = &zone->filled_polygons[1];
  assert(back->geometry_valid);
  assert(!back->island);
  assert(back->layer == BOARD_LAYER_B_CU);
  assert(back->polygon.count == 4u);
  assert(g2_polygon_validate(back->polygon) == G2_OK);

  arena_destroy(&arena);
}

static G2Arc test_upper_semicircle(void) {
  return (G2Arc){.center = {0, 0},
                 .start = {10000000, 0},
                 .end = {-10000000, 0},
                 .direction = G2_ARC_CCW,
                 .full_circle = false};
}

static void test_arc_segment_interior_crossing(void) {
  G2Arc arc = test_upper_semicircle();
  bool intersects = false;

  assert(g2_arc_segment_intersects(arc, (G2Point){-8000000, 8000000},
                                   (G2Point){8000000, 8000000}, 0,
                                   &intersects) == G2_OK);

  assert(intersects);
}

static void test_arc_segment_finite_width_tangent(void) {
  G2Arc arc = test_upper_semicircle();
  bool intersects = false;

  assert(g2_arc_segment_intersects(arc, (G2Point){-5000000, 9000000},
                                   (G2Point){5000000, 9000000}, 1000000,
                                   &intersects) == G2_OK);

  assert(intersects);
}

static void test_arc_segment_rejects_opposite_semicircle(void) {
  G2Arc arc = test_upper_semicircle();
  bool intersects = false;

  assert(g2_arc_segment_intersects(arc, (G2Point){-8000000, -8000000},
                                   (G2Point){8000000, -8000000}, 0,
                                   &intersects) == G2_OK);

  assert(!intersects);
}

static G2Arc make_right_arc(G2Point center) {
  return (G2Arc){.center = center,
                 .start = {center.x + 4000000, center.y - 3000000},
                 .end = {center.x + 4000000, center.y + 3000000},
                 .direction = G2_ARC_CCW,
                 .full_circle = false};
}

static G2Arc make_left_arc(G2Point center) {
  return (G2Arc){.center = center,
                 .start = {center.x - 4000000, center.y + 3000000},
                 .end = {center.x - 4000000, center.y - 3000000},
                 .direction = G2_ARC_CCW,
                 .full_circle = false};
}

static void test_arc_arc_interior_radial_contact(void) {
  G2Arc a = make_right_arc((G2Point){0, 0});
  G2Arc b = make_left_arc((G2Point){12000000, 0});

  bool intersects = false;

  assert(g2_arc_arc_intersects(a, b, 2100000, &intersects) == G2_OK);

  assert(intersects);

  intersects = false;

  assert(g2_arc_arc_intersects(a, b, 1900000, &intersects) == G2_OK);

  assert(!intersects);
}

static void test_arc_arc_concentric_overlap(void) {
  G2Arc a = {.center = {0, 0},
             .start = {5000000, 0},
             .end = {-5000000, 0},
             .direction = G2_ARC_CCW,
             .full_circle = false};

  G2Arc b = {.center = {0, 0},
             .start = {0, -4000000},
             .end = {0, 4000000},
             .direction = G2_ARC_CCW,
             .full_circle = false};

  bool intersects = false;

  assert(g2_arc_arc_intersects(a, b, 1000000, &intersects) == G2_OK);

  assert(intersects);

  intersects = false;

  assert(g2_arc_arc_intersects(a, b, 900000, &intersects) == G2_OK);

  assert(!intersects);
}

static void test_arc_arc_disjoint_concentric_sweeps(void) {
  G2Arc a = make_right_arc((G2Point){0, 0});
  G2Arc b = make_left_arc((G2Point){0, 0});

  bool intersects = false;

  assert(g2_arc_arc_intersects(a, b, 1000000, &intersects) == G2_OK);

  assert(!intersects);
}

static void test_arc_arc_crossing_full_circles_intersect(void) {
  G2Arc a = {.center = {0, 0},
             .start = {5000000, 0},
             .end = {5000000, 0},
             .direction = G2_ARC_CCW,
             .full_circle = true};

  G2Arc b = {.center = {8000000, 0},
             .start = {13000000, 0},
             .end = {13000000, 0},
             .direction = G2_ARC_CCW,
             .full_circle = true};

  bool intersects = false;

  assert(g2_arc_arc_intersects(a, b, 0, &intersects) == G2_OK);
  assert(intersects);
}

static void test_kicad_serializer_writes_typed_footprint_position(void) {
#ifndef COPPER_TEST_SOURCE_DIR
#error COPPER_TEST_SOURCE_DIR must be defined for board geometry tests
#endif
  char path[1024];
  int n = snprintf(path, sizeof(path),
                   "%s/tests/fixtures/geometry/trapezoid_pad.kicad_pcb",
                   COPPER_TEST_SOURCE_DIR);
  assert(n > 0 && (size_t)n < sizeof(path));

  Arena arena;
  arena_init(&arena, 2u * 1024u * 1024u);
  Board board;
  BoardDiag diag;
  assert(board_load_kicad(path, &arena, &board, &diag) == BOARD_OK);
  assert(board.footprint_count > 0u);

  BoardFootprint *fp = &board.footprints[0];
  G2Nm dx = 2300000;
  G2Nm dy = 1700000;
  G2Point expected = {fp->pos.x + dx, fp->pos.y + dy};
  fp->pos = expected;

  for (size_t i = 0u; i < board.pad_count; ++i) {
    BoardPad *pad = &board.pads[i];
    if (pad->footprint != 0u)
      continue;
    pad->pos.x += dx;
    pad->pos.y += dy;
  }
  assert((size_t)fp->first_court <= board.court_pt_count);
  assert((size_t)fp->court_count <= board.court_pt_count - fp->first_court);
  for (size_t i = 0u; i < fp->court_count; ++i) {
    board.court_pts[fp->first_court + i].x += dx;
    board.court_pts[fp->first_court + i].y += dy;
  }
  assert(board_validate(&board, &diag) == BOARD_OK);

  char *serialized = NULL;
  size_t serialized_length = 0u;
  assert(board_kicad_serialize_with_tracks(&board, &arena, &serialized,
                                           &serialized_length) == BOARD_OK);
  assert(serialized != NULL && serialized_length > 0u);

  IRError error;
  IRNode *root = ir_parse(&arena, serialized, serialized_length, &error);
  assert(root != NULL);
  const IRNode *footprint_node = NULL;
  for (const IRNode *node = root->first_child; node; node = node->next) {
    const IRNode *head = ir_list_head(node);
    if (head && head->kind == IR_NODE_ATOM && head->text &&
        strcmp(head->text, "footprint") == 0) {
      footprint_node = node;
      break;
    }
  }
  assert(footprint_node != NULL);
  const IRNode *at = ir_list_find(footprint_node, "at");
  assert(at != NULL);
  G2Nm actual_x = 0, actual_y = 0;
  assert(ir_atom_to_nm(ir_child_at(at, 1u), &actual_x) == IR_STATUS_OK);
  assert(ir_atom_to_nm(ir_child_at(at, 2u), &actual_y) == IR_STATUS_OK);
  assert(actual_x == expected.x);
  assert(actual_y == expected.y);

  ir_string_free(serialized);
  arena_destroy(&arena);
}

int main(void) {
  test_arc_from_three_points_exact_center_and_direction();
  test_arc_from_three_points_rejects_unsupported_geometry();
  test_arc_segment_interior_crossing();
  test_arc_segment_finite_width_tangent();
  test_arc_segment_rejects_opposite_semicircle();

  test_kicad_zone_fill_polygons_are_loaded();
  test_kicad_serializer_writes_typed_footprint_position();

  test_odd_dimension_pad_aabb_rounds_outward();
  test_trapezoid_aabb_includes_rect_delta();
  test_board_validate_rejects_degenerate_trapezoid();
  test_odd_edge_width_bounds_round_outward();
  test_kicad_footprint_at_marks_placed();
  test_kicad_rect_delta_is_retained();
  test_arc_arc_interior_radial_contact();
  test_arc_arc_concentric_overlap();
  test_arc_arc_disjoint_concentric_sweeps();
  test_arc_arc_crossing_full_circles_intersect();

  puts("Copper board geometry tests: PASS");
  return 0;
}
