#include "connectivity.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

typedef enum ConductiveObjectKind {
  CONDUCTIVE_PAD = 0,
  CONDUCTIVE_PAD_PRIMITIVE,
  CONDUCTIVE_TRACK,
  CONDUCTIVE_VIA,
  CONDUCTIVE_ARC,
  CONDUCTIVE_ZONE
} ConductiveObjectKind;

typedef struct ConductiveObject {
  ConductiveObjectKind kind;

  /* Index in the corresponding Board array. */
  uint32_t source_index;

  /* Pad primitive or zone-fill index. */
  uint32_t sub_index;

  uint32_t net_id;
  BoardLayerMask layers;

  G2Shape shape;

  /* Arc-track-specific geometry. */
  G2Arc arc;
  G2Nm arc_radius;

  /* Broad-phase geometry. */
  G2Aabb bounds;

  bool is_arc;
  bool bounds_supported;
  bool shape_supported;
} ConductiveObject;

static bool checked_sub_nm(G2Nm a, G2Nm b, G2Nm *out);

static void mark_net_incomplete(size_t *unsupported, const char **reason,
                                size_t net_index, const char *reason_code);

static void graph_note_unsupported_object(CopperConnectivityGraph *graph);

static G2Status arc_rounded_rect_intersects(const ConductiveObject *arc_object,
                                            G2RoundedRect rect,
                                            bool *out_intersects);

static CopperConnectivityStatus
connect_arc_pair(const Board *board, const ConductiveObject *arc_object,
                 const ConductiveObject *other, uint32_t *parents,
                 uint8_t *ranks, CopperConnectivityGraph *graph,
                 size_t *net_unsupported, const char **net_unsupported_reason,
                 size_t arc_index, size_t other_index);

static size_t find_net_index(const Board *board, uint32_t net_id) {
  for (size_t i = 0; i < board->net_count; ++i)
    if (board->nets[i].id == net_id)
      return i;
  return SIZE_MAX;
}

static CopperNetPurpose net_purpose(const CopperConnectivityOptions *options,
                                    uint32_t net_id) {
  if (!options)
    return COPPER_NET_PURPOSE_UNSPECIFIED;
  for (size_t i = 0; i < options->policy_count; ++i)
    if (options->policies[i].net_id == net_id)
      return options->policies[i].purpose;
  return COPPER_NET_PURPOSE_UNSPECIFIED;
}

const char *copper_net_purpose_name(CopperNetPurpose purpose) {
  switch (purpose) {
  case COPPER_NET_PURPOSE_FUNCTIONAL:
    return "FUNCTIONAL";
  case COPPER_NET_PURPOSE_POWER:
    return "POWER";
  case COPPER_NET_PURPOSE_TEST_POINT:
    return "TEST_POINT";
  case COPPER_NET_PURPOSE_RESERVED:
    return "RESERVED";
  case COPPER_NET_PURPOSE_UNSPECIFIED:
  default:
    return "UNSPECIFIED";
  }
}

static bool layer_mask_has_copper(BoardLayerMask mask) {
  for (unsigned i = 0; i < (unsigned)BOARD_LAYER_COUNT; ++i) {
    BoardLayer layer = (BoardLayer)i;
    if (board_layer_is_copper(layer) && (mask & BOARD_LAYER_BIT(layer)) != 0u)
      return true;
  }
  return false;
}

static BoardLayerMask via_layer_mask(const BoardVia *via) {
  BoardLayerMask mask = 0;
  if (!via || via->from < BOARD_LAYER_F_CU || via->from >= BOARD_LAYER_COUNT ||
      via->to < BOARD_LAYER_F_CU || via->to >= BOARD_LAYER_COUNT ||
      !board_layer_is_copper(via->from) || !board_layer_is_copper(via->to))
    return 0;
  unsigned first = (unsigned)(via->from < via->to ? via->from : via->to);
  unsigned last = (unsigned)(via->from > via->to ? via->from : via->to);
  for (unsigned i = first; i <= last; ++i) {
    if (board_layer_is_copper((BoardLayer)i))
      mask |= BOARD_LAYER_BIT(i);
  }
  return mask;
}

static bool checked_add_nm(G2Nm a, G2Nm b, G2Nm *out) {
  if (!out || (b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    return false;
  *out = a + b;
  return true;
}

static bool arc_track_aabb(G2Arc arc, G2Nm radius, G2Aabb *out) {
  if (!out || radius <= 0)
    return false;

  G2Aabb centerline;

  if (g2_arc_aabb(arc, &centerline) != G2_OK)
    return false;

  if (!checked_sub_nm(centerline.min.x, radius, &out->min.x) ||
      !checked_sub_nm(centerline.min.y, radius, &out->min.y) ||
      !checked_add_nm(centerline.max.x, radius, &out->max.x) ||
      !checked_add_nm(centerline.max.y, radius, &out->max.y))
    return false;

  return out->min.x >= -G2_COORD_MAX_NM && out->min.y >= -G2_COORD_MAX_NM &&
         out->max.x <= G2_COORD_MAX_NM && out->max.y <= G2_COORD_MAX_NM;
}

static bool connectivity_aabb_overlaps(G2Aabb a, G2Aabb b) {
  return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y &&
         a.max.y >= b.min.y;
}

static bool checked_sub_nm(G2Nm a, G2Nm b, G2Nm *out) {
  if (!out || (b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b))
    return false;
  *out = a - b;
  return true;
}

bool copper_board_pad_shape(const BoardPad *pad, G2Shape *out) {
  if (!pad || !out || pad->size.x <= 0 || pad->size.y <= 0 ||
      !pad->rotation_exact || (pad->rot_mdeg % 90000) != 0 ||
      (pad->size.x & 1) != 0 || (pad->size.y & 1) != 0)
    return false;
  G2Nm hx = pad->size.x / 2;
  G2Nm hy = pad->size.y / 2;
  if (pad->shape == BOARD_PAD_CIRCLE) {
    if (pad->size.x != pad->size.y)
      return false;
    out->kind = G2_SHAPE_CIRCLE;
    out->as.circle.center = pad->pos;
    out->as.circle.radius = hx;
    return true;
  }
  if (pad->shape == BOARD_PAD_OVAL) {
    G2Nm radius = hx < hy ? hx : hy;
    G2Point local_a = {0, 0}, local_b = {0, 0};
    if (pad->size.x > pad->size.y) {
      local_a.x = -(hx - radius);
      local_b.x = hx - radius;
    } else if (pad->size.y > pad->size.x) {
      local_a.y = -(hy - radius);
      local_b.y = hy - radius;
    }
    G2Point a_offset, b_offset;
    bool exact_a = false, exact_b = false;
    if (board_rotate(local_a, pad->rot_mdeg, &a_offset, &exact_a) != BOARD_OK ||
        board_rotate(local_b, pad->rot_mdeg, &b_offset, &exact_b) != BOARD_OK ||
        !exact_a || !exact_b)
      return false;
    out->kind = G2_SHAPE_CAPSULE;
    if (!checked_add_nm(pad->pos.x, a_offset.x, &out->as.capsule.a.x) ||
        !checked_add_nm(pad->pos.y, a_offset.y, &out->as.capsule.a.y) ||
        !checked_add_nm(pad->pos.x, b_offset.x, &out->as.capsule.b.x) ||
        !checked_add_nm(pad->pos.y, b_offset.y, &out->as.capsule.b.y))
      return false;
    out->as.capsule.radius = radius;
    return true;
  }
  if (pad->shape == BOARD_PAD_RECT || pad->shape == BOARD_PAD_TRAPEZOID) {
    G2Point local_vertices[4];
    if (pad->shape == BOARD_PAD_RECT) {
      local_vertices[0] = (G2Point){-hx, -hy};
      local_vertices[1] = (G2Point){hx, -hy};
      local_vertices[2] = (G2Point){hx, hy};
      local_vertices[3] = (G2Point){-hx, hy};
    } else {
      /* Match KiCad's TransformTrapezoidToPolygon: the pad half-size
       * is integer-truncated, then the full rect_delta is added to
       * the corresponding corner coordinates. */
      G2Nm dx = pad->trapezoid_delta.x;
      G2Nm dy = pad->trapezoid_delta.y;
      bool has_dx = pad->trapezoid_delta.x != 0;
      bool has_dy = pad->trapezoid_delta.y != 0;
      uint64_t abs_dx =
          has_dx ? (pad->trapezoid_delta.x < 0
                        ? (uint64_t)(-(pad->trapezoid_delta.x + 1)) + 1u
                        : (uint64_t)pad->trapezoid_delta.x)
                 : 0u;
      uint64_t abs_dy =
          has_dy ? (pad->trapezoid_delta.y < 0
                        ? (uint64_t)(-(pad->trapezoid_delta.y + 1)) + 1u
                        : (uint64_t)pad->trapezoid_delta.y)
                 : 0u;
      if ((has_dx && has_dy) ||
          (has_dx && abs_dx >= (uint64_t)pad->size.y / 2u) ||
          (has_dy && abs_dy >= (uint64_t)pad->size.x / 2u))
        return false;
      /* KiCad corner order, in local pad coordinates. */
      if (!checked_add_nm(-hx, dy, &local_vertices[0].x) ||
          !checked_sub_nm(-hy, dx, &local_vertices[0].y) ||
          !checked_sub_nm(hx, dy, &local_vertices[1].x) ||
          !checked_add_nm(-hy, dx, &local_vertices[1].y) ||
          !checked_add_nm(hx, dy, &local_vertices[2].x) ||
          !checked_sub_nm(hy, dx, &local_vertices[2].y) ||
          !checked_sub_nm(-hx, dy, &local_vertices[3].x) ||
          !checked_add_nm(hy, dx, &local_vertices[3].y))
        return false;
    }
    out->kind = G2_SHAPE_QUAD;
    for (size_t i = 0; i < 4u; ++i) {
      G2Point rotated;
      bool exact = false;
      if (board_rotate(local_vertices[i], pad->rot_mdeg, &rotated, &exact) !=
              BOARD_OK ||
          !exact)
        return false;
      if (!checked_add_nm(pad->pos.x, rotated.x, &out->as.quad.vertices[i].x) ||
          !checked_add_nm(pad->pos.y, rotated.y, &out->as.quad.vertices[i].y))
        return false;
    }
    return true;
  }
  if (pad->shape == BOARD_PAD_ROUNDRECT) {
    if (pad->roundrect_ratio_ppm < 0 || pad->roundrect_ratio_ppm > 500000)
      return false;
    G2Nm minimum = pad->size.x < pad->size.y ? pad->size.x : pad->size.y;
    /* Compute minimum * ratio / 1e6 without overflowing signed 64-bit.
     * The ratio is bounded to 0..500000, so quotient * ratio remains
     * <= minimum / 2 and the remainder product is < 5e11. */
    uint64_t minimum_u = (uint64_t)minimum;
    uint64_t ratio_u = (uint64_t)pad->roundrect_ratio_ppm;
    uint64_t quotient = minimum_u / UINT64_C(1000000);
    uint64_t remainder = minimum_u % UINT64_C(1000000);
    uint64_t remainder_product = remainder * ratio_u;
    if (remainder_product % UINT64_C(1000000) != 0u)
      return false;
    uint64_t radius_u =
        quotient * ratio_u + remainder_product / UINT64_C(1000000);
    if (radius_u > (uint64_t)INT64_MAX)
      return false;
    G2Nm radius = (G2Nm)radius_u;
    G2Nm core_hx = hx - radius;
    G2Nm core_hy = hy - radius;
    if (pad->rot_mdeg % 180000 == 90000) {
      G2Nm swap = core_hx;
      core_hx = core_hy;
      core_hy = swap;
    }
    if (core_hx < 0 || core_hy < 0)
      return false;
    out->kind = G2_SHAPE_ROUNDED_RECT;
    if (!checked_sub_nm(pad->pos.x, core_hx,
                        &out->as.rounded_rect.core.min.x) ||
        !checked_sub_nm(pad->pos.y, core_hy,
                        &out->as.rounded_rect.core.min.y) ||
        !checked_add_nm(pad->pos.x, core_hx,
                        &out->as.rounded_rect.core.max.x) ||
        !checked_add_nm(pad->pos.y, core_hy, &out->as.rounded_rect.core.max.y))
      return false;
    out->as.rounded_rect.radius = radius;
    return true;
  }
  return false;
}

static bool track_shape(const BoardTrack *track, G2Shape *out) {
  if (!track || !out || track->width <= 0 || (track->width & 1) != 0)
    return false;
  out->kind = G2_SHAPE_CAPSULE;
  out->as.capsule.a = track->a;
  out->as.capsule.b = track->b;
  out->as.capsule.radius = track->width / 2;
  return true;
}

static bool via_shape(const BoardVia *via, G2Shape *out) {
  if (!via || !out || via->size <= 0 || (via->size & 1) != 0 || !via->plated ||
      via->type == BOARD_VIA_UNKNOWN)
    return false;
  out->kind = G2_SHAPE_CIRCLE;
  out->as.circle.center = via->pos;
  out->as.circle.radius = via->size / 2;
  return true;
}

static uint32_t root_find(uint32_t *parents, uint32_t value) {
  uint32_t root = value;
  while (parents[root] != root)
    root = parents[root];
  while (parents[value] != value) {
    uint32_t next = parents[value];
    parents[value] = root;
    value = next;
  }
  return root;
}

static void root_union(uint32_t *parents, uint8_t *ranks, uint32_t a,
                       uint32_t b) {
  a = root_find(parents, a);
  b = root_find(parents, b);
  if (a == b)
    return;
  if (ranks[a] < ranks[b]) {
    uint32_t tmp = a;
    a = b;
    b = tmp;
  }
  parents[b] = a;
  if (ranks[a] == ranks[b] && ranks[a] != UINT8_MAX)
    ++ranks[a];
}

static void graph_record_contact(CopperConnectivityGraph *graph, size_t node_a,
                                 size_t node_b, uint32_t net_id,
                                 BoardLayerMask common_layers) {
  if (!graph)
    return;

  if (node_a == node_b || node_a >= graph->node_count ||
      node_b >= graph->node_count || node_a > UINT32_MAX ||
      node_b > UINT32_MAX || common_layers == 0u) {
    graph->contacts_complete = false;
    return;
  }

  if (graph->contact_count >= graph->contact_capacity || !graph->contacts) {
    if (graph->dropped_contact_count < SIZE_MAX)
      ++graph->dropped_contact_count;

    graph->contacts_complete = false;
    return;
  }

  CopperConnectivityGraphContact *contact =
      &graph->contacts[graph->contact_count++];

  contact->node_a = (uint32_t)node_a;
  contact->node_b = (uint32_t)node_b;
  contact->net_id = net_id;
  contact->common_layers = common_layers;
}

static void graph_note_unsupported_object(CopperConnectivityGraph *graph) {
  if (!graph)
    return;

  graph->geometry_complete = false;

  if (graph->unsupported_object_count < SIZE_MAX)
    ++graph->unsupported_object_count;
}

static CopperConnectivityStatus connect_intersecting_pair(
    const Board *board, const ConductiveObject *objects, uint32_t *parents,
    uint8_t *ranks, CopperConnectivityGraph *graph, size_t *net_unsupported,
    const char **net_unsupported_reason, size_t object_i, size_t object_j) {
  if (objects[object_i].net_id != objects[object_j].net_id ||
      (objects[object_i].layers & objects[object_j].layers) == 0u)
    return COPPER_CONNECTIVITY_OK;

  if (objects[object_i].is_arc)
    return connect_arc_pair(board, &objects[object_i], &objects[object_j],
                            parents, ranks, graph, net_unsupported,
                            net_unsupported_reason, object_i, object_j);

  if (objects[object_j].is_arc)
    return connect_arc_pair(board, &objects[object_j], &objects[object_i],
                            parents, ranks, graph, net_unsupported,
                            net_unsupported_reason, object_j, object_i);

  bool intersects = false;
  G2Status geometry_status = g2_shapes_intersect(
      objects[object_i].shape, objects[object_j].shape, &intersects);
  if (geometry_status == G2_ERR_UNSUPPORTED) {
    size_t net_index = find_net_index(board, objects[object_i].net_id);
    if (net_index != SIZE_MAX)
      mark_net_incomplete(net_unsupported, net_unsupported_reason, net_index,
                          "MODEL_UNSUPPORTED_INTERSECTION");
    return COPPER_CONNECTIVITY_OK;
  }

  if (geometry_status != G2_OK)
    return COPPER_CONNECTIVITY_ERR_GEOMETRY;
  if (intersects) {
    root_union(parents, ranks, (uint32_t)object_i, (uint32_t)object_j);

    graph_record_contact(graph, object_i, object_j, objects[object_i].net_id,
                         objects[object_i].layers & objects[object_j].layers);
  }

  return COPPER_CONNECTIVITY_OK;
}

static bool arc_endpoint_cap_intersects(const ConductiveObject *arc_object,
                                        const ConductiveObject *other,
                                        bool *out_intersects) {
  if (!arc_object || !other || !out_intersects || !arc_object->is_arc ||
      other->is_arc || !other->shape_supported)
    return false;

  G2Shape cap;
  memset(&cap, 0, sizeof(cap));

  cap.kind = G2_SHAPE_CIRCLE;
  cap.as.circle.radius = arc_object->arc_radius;

  cap.as.circle.center = arc_object->arc.start;

  G2Status status = g2_shapes_intersect(cap, other->shape, out_intersects);

  if (status != G2_OK || *out_intersects)
    return status == G2_OK;

  cap.as.circle.center = arc_object->arc.end;

  status = g2_shapes_intersect(cap, other->shape, out_intersects);

  return status == G2_OK;
}

static G2Status arc_polygon_intersects(const ConductiveObject *arc_object,
                                       G2Polygon polygon,
                                       bool *out_intersects) {
  if (!arc_object || !out_intersects || !arc_object->is_arc)
    return G2_ERR_ARGUMENT;

  *out_intersects = false;

  G2Status status = g2_polygon_validate(polygon);
  if (status != G2_OK)
    return status;

  G2Order order;

  /*
   * 1. Arc endpoints against the filled polygon.
   *
   * This also handles the case where an arc endpoint is
   * completely inside the polygon.
   */
  G2Point endpoints[2] = {arc_object->arc.start, arc_object->arc.end};

  for (size_t i = 0; i < 2u; ++i) {
    status = g2_compare_point_polygon_distance(endpoints[i], polygon,
                                               arc_object->arc_radius, &order);

    if (status != G2_OK)
      return status;

    if (order != G2_ORDER_GREATER) {
      *out_intersects = true;
      return G2_OK;
    }
  }

  /*
   * 2. Polygon vertices against the finite arc.
   */
  for (size_t i = 0; i < polygon.count; ++i) {
    status = g2_compare_point_arc_distance(polygon.vertices[i], arc_object->arc,
                                           arc_object->arc_radius, &order);

    if (status != G2_OK)
      return status;

    if (order != G2_ORDER_GREATER) {
      *out_intersects = true;
      return G2_OK;
    }
  }

  /*
   * 3. Every polygon boundary edge against the arc.
   *
   * This handles interior arc crossings that endpoint
   * checks alone cannot detect.
   */
  for (size_t i = 0; i < polygon.count; ++i) {
    size_t next = (i + 1u) % polygon.count;

    bool edge_intersects = false;

    status = g2_arc_segment_intersects(
        arc_object->arc, polygon.vertices[i], polygon.vertices[next],
        arc_object->arc_radius, &edge_intersects);

    if (status != G2_OK)
      return status;

    if (edge_intersects) {
      *out_intersects = true;
      return G2_OK;
    }
  }

  return G2_OK;
}

static G2Status arc_rounded_rect_intersects(const ConductiveObject *arc_object,
                                            G2RoundedRect rect,
                                            bool *out_intersects) {
  if (!arc_object || !out_intersects || !arc_object->is_arc)
    return G2_ERR_ARGUMENT;
  *out_intersects = false;

  G2Status status = g2_rounded_rect_validate(rect);
  if (status != G2_OK)
    return status;

  G2Order order;
  status = g2_compare_point_rounded_rect_distance(
      arc_object->arc.start, rect, arc_object->arc_radius, &order);
  if (status != G2_OK)
    return status;
  if (order != G2_ORDER_GREATER) {
    *out_intersects = true;
    return G2_OK;
  }
  status = g2_compare_point_rounded_rect_distance(
      arc_object->arc.end, rect, arc_object->arc_radius, &order);
  if (status != G2_OK)
    return status;
  if (order != G2_ORDER_GREATER) {
    *out_intersects = true;
    return G2_OK;
  }

  const G2Nm min_x = rect.core.min.x;
  const G2Nm min_y = rect.core.min.y;
  const G2Nm max_x = rect.core.max.x;
  const G2Nm max_y = rect.core.max.y;
  const G2Nm radius = rect.radius;

  if (radius == 0) {
    G2Point vertices[4] = {
        {min_x, min_y}, {max_x, min_y}, {max_x, max_y}, {min_x, max_y}};
    G2Polygon polygon = {.vertices = vertices, .count = 4u};
    return arc_polygon_intersects(arc_object, polygon, out_intersects);
  }

  G2Nm bottom_y, top_y, right_x, left_x;
  if (!checked_sub_nm(min_y, radius, &bottom_y) ||
      !checked_add_nm(max_y, radius, &top_y) ||
      !checked_add_nm(max_x, radius, &right_x) ||
      !checked_sub_nm(min_x, radius, &left_x))
    return G2_ERR_OVERFLOW;

  /* Four straight tangent sides of the rounded rectangle boundary. */
  G2Point side_a[4] = {
      {min_x, bottom_y}, {right_x, min_y}, {left_x, min_y}, {min_x, top_y}};
  G2Point side_b[4] = {
      {max_x, bottom_y}, {right_x, max_y}, {left_x, max_y}, {max_x, top_y}};

  for (size_t i = 0; i < 4u; ++i) {
    bool edge_contact = false;
    status = g2_arc_segment_intersects(arc_object->arc, side_a[i], side_b[i],
                                       arc_object->arc_radius, &edge_contact);
    if (status != G2_OK)
      return status;
    if (edge_contact) {
      *out_intersects = true;
      return G2_OK;
    }
  }

  G2Nm combined_radius;
  if (!checked_add_nm(arc_object->arc_radius, radius, &combined_radius))
    return G2_ERR_OVERFLOW;

  /* Four finite quarter-circle corner boundaries, in clockwise sweep. */
  G2Arc corners[4] = {{.center = {min_x, min_y},
                       .start = {min_x, bottom_y},
                       .end = {left_x, min_y},
                       .direction = G2_ARC_CW,
                       .full_circle = false},
                      {.center = {max_x, min_y},
                       .start = {right_x, min_y},
                       .end = {max_x, bottom_y},
                       .direction = G2_ARC_CW,
                       .full_circle = false},
                      {.center = {max_x, max_y},
                       .start = {max_x, top_y},
                       .end = {right_x, max_y},
                       .direction = G2_ARC_CW,
                       .full_circle = false},
                      {.center = {min_x, max_y},
                       .start = {left_x, max_y},
                       .end = {min_x, top_y},
                       .direction = G2_ARC_CW,
                       .full_circle = false}};

  for (size_t i = 0; i < 4u; ++i) {
    bool corner_contact = false;
    status = g2_arc_arc_intersects(arc_object->arc, corners[i], combined_radius,
                                   &corner_contact);
    if (status != G2_OK)
      return status;
    if (corner_contact) {
      *out_intersects = true;
      return G2_OK;
    }
  }

  return G2_OK;
}

static CopperConnectivityStatus
connect_arc_pair(const Board *board, const ConductiveObject *arc_object,
                 const ConductiveObject *other, uint32_t *parents,
                 uint8_t *ranks, CopperConnectivityGraph *graph,
                 size_t *net_unsupported, const char **net_unsupported_reason,
                 size_t arc_index, size_t other_index) {
  if (!arc_object->bounds_supported || !other->bounds_supported) {
    size_t net_index = find_net_index(board, arc_object->net_id);

    if (net_index != SIZE_MAX)
      mark_net_incomplete(net_unsupported, net_unsupported_reason, net_index,
                          "MODEL_UNSUPPORTED_ARC_BOUNDS");

    return COPPER_CONNECTIVITY_OK;
  }

  if (!connectivity_aabb_overlaps(arc_object->bounds, other->bounds))
    return COPPER_CONNECTIVITY_OK;

  bool intersects = false;
  bool resolved = false;
  G2Status geometry_status = G2_OK;

  if (other->is_arc) {
    G2Nm combined_radius;

    if (!checked_add_nm(arc_object->arc_radius, other->arc_radius,
                        &combined_radius)) {
      return COPPER_CONNECTIVITY_ERR_GEOMETRY;
    }

    geometry_status = g2_arc_arc_intersects(arc_object->arc, other->arc,
                                            combined_radius, &intersects);

    resolved = geometry_status == G2_OK;
  } else if (other->shape.kind == G2_SHAPE_CIRCLE) {
    /*
     * Arc to circular pad or plated via.
     */
    G2Nm combined_radius;

    if (!checked_add_nm(arc_object->arc_radius, other->shape.as.circle.radius,
                        &combined_radius))
      return COPPER_CONNECTIVITY_ERR_GEOMETRY;

    G2Order order = G2_ORDER_GREATER;

    geometry_status =
        g2_compare_point_arc_distance(other->shape.as.circle.center,
                                      arc_object->arc, combined_radius, &order);

    resolved = geometry_status == G2_OK;

    if (resolved)
      intersects = order != G2_ORDER_GREATER;
  } else if (other->shape.kind == G2_SHAPE_CAPSULE) {
    /*
     * Arc to a capsule:
     * straight track or oval pad.
     */
    G2Nm combined_radius;

    if (!checked_add_nm(arc_object->arc_radius, other->shape.as.capsule.radius,
                        &combined_radius))
      return COPPER_CONNECTIVITY_ERR_GEOMETRY;

    geometry_status = g2_arc_segment_intersects(
        arc_object->arc, other->shape.as.capsule.a, other->shape.as.capsule.b,
        combined_radius, &intersects);

    resolved = geometry_status == G2_OK;
  } else if (other->shape.kind == G2_SHAPE_SEGMENT) {
    /*
     * Arc to zero-width geometric segment.
     */
    geometry_status = g2_arc_segment_intersects(
        arc_object->arc, other->shape.as.segment.a, other->shape.as.segment.b,
        arc_object->arc_radius, &intersects);

    resolved = geometry_status == G2_OK;
  } else if (other->shape.kind == G2_SHAPE_QUAD) {
    /*
     * Arc to rectangle or trapezoid.
     */
    G2Polygon polygon = {.vertices = other->shape.as.quad.vertices,
                         .count = 4u};

    geometry_status = arc_polygon_intersects(arc_object, polygon, &intersects);

    resolved = geometry_status == G2_OK;
  } else if (other->shape.kind == G2_SHAPE_POLYGON) {
    /*
     * Arc to arbitrary validated polygon.
     */
    geometry_status = arc_polygon_intersects(
        arc_object, other->shape.as.polygon, &intersects);

    resolved = geometry_status == G2_OK;
  } else if (other->shape.kind == G2_SHAPE_ROUNDED_RECT) {
    geometry_status = arc_rounded_rect_intersects(
        arc_object, other->shape.as.rounded_rect, &intersects);
    resolved = geometry_status == G2_OK;
  } else {
    /*
     * Conservative endpoint-cap fallback.
     *
     * A positive result proves contact. A negative result
     * does not prove that the arc interior is clear.
     */
    if (!arc_endpoint_cap_intersects(arc_object, other, &intersects)) {
      geometry_status = G2_ERR_UNSUPPORTED;
    } else {
      resolved = intersects;
    }
  }

  if (geometry_status == G2_ERR_UNSUPPORTED) {
    size_t net_index = find_net_index(board, arc_object->net_id);

    if (net_index != SIZE_MAX)
      mark_net_incomplete(net_unsupported, net_unsupported_reason, net_index,
                          "MODEL_UNSUPPORTED_ARC_INTERSECTION");

    return COPPER_CONNECTIVITY_OK;
  }

  if (geometry_status != G2_OK)
    return COPPER_CONNECTIVITY_ERR_GEOMETRY;

  if (intersects) {
    root_union(parents, ranks, (uint32_t)arc_index, (uint32_t)other_index);

    graph_record_contact(graph, arc_index, other_index, arc_object->net_id,
                         arc_object->layers & other->layers);
  } else if (!resolved) {
    size_t net_index = find_net_index(board, arc_object->net_id);

    if (net_index != SIZE_MAX)
      mark_net_incomplete(net_unsupported, net_unsupported_reason, net_index,
                          "MODEL_UNSUPPORTED_ARC_INTERSECTION");
  }

  return COPPER_CONNECTIVITY_OK;
}

static bool append_finding(CopperReport *findings, Arena *arena,
                           const CopperNetConnectivity *net, bool warning) {
  if (!findings)
    return true;
  ReportFinding finding;
  memset(&finding, 0, sizeof(finding));
  finding.status = net->status;
  finding.severity = warning ? REPORT_SEVERITY_WARNING : REPORT_SEVERITY_INFO;
  finding.reason_code = net->reason_code;
  finding.rule_id = "connectivity.complete";
  finding.kind = "net_connectivity";
  finding.object = net->net_name ? net->net_name : "unnamed_net";
  finding.object_index = SIZE_MAX;
  char *detail = NULL;
  if (arena) {
    detail = (char *)arena_alloc(arena, 320u);
    if (!detail)
      return false;
    const char *explanation = "Connectivity result.";
    switch (net->status) {
    case REPORT_PASS:
      explanation =
          warning
              ? "Singleton allowed by explicit test-point/reserved policy."
              : "All required pads belong to one physical copper component.";
      break;
    case REPORT_FAIL:
      explanation = "Required pads or copper objects form disconnected "
                    "physical components.";
      break;
    case REPORT_UNVERIFIED:
      explanation = "Connectivity cannot be proven because the relevant "
                    "geometry model is incomplete.";
      break;
    case REPORT_NOT_APPLICABLE:
      explanation =
          "No eligible electrical pad endpoints exist for this net check.";
      break;
    case REPORT_INVALID_INPUT:
      explanation = "Board contains an invalid net or geometry reference.";
      break;
    }
    (void)snprintf(detail, 320u,
                   "%s Pads=%zu; pad_components=%zu; conductor_components=%zu; "
                   "orphan_components=%zu; unsupported_objects=%zu.",
                   explanation, net->pad_count, net->pad_components,
                   net->connected_components, net->orphan_conductor_components,
                   net->unsupported_objects);
    finding.detail = detail;
  }
  return report_add(findings, &finding);
}

static void mark_net_incomplete(size_t *unsupported, const char **reason,
                                size_t net_index, const char *reason_code) {
  if (unsupported[net_index] != SIZE_MAX)
    ++unsupported[net_index];
  if (!reason[net_index])
    reason[net_index] = reason_code;
}

static void count_result(CopperConnectivityReport *out,
                         const CopperNetConnectivity *net, bool warning) {
  switch (net->status) {
  case REPORT_PASS:
    ++out->pass_count;
    break;
  case REPORT_FAIL:
    ++out->fail_count;
    break;
  case REPORT_UNVERIFIED:
    ++out->unverified_count;
    break;
  case REPORT_NOT_APPLICABLE:
    ++out->not_applicable_count;
    break;
  case REPORT_INVALID_INPUT:
    ++out->invalid_input_count;
    break;
  }
  if (warning)
    ++out->warning_count;
}

static CopperBoardObjectRef
conductive_object_ref(const Board *board, const ConductiveObject *object) {

  if (!board || !object)
    return (CopperBoardObjectRef){0};

  switch (object->kind) {

  case CONDUCTIVE_PAD:
    return copper_board_ref_pad(board, object->source_index);

  case CONDUCTIVE_PAD_PRIMITIVE:
    return copper_board_ref_pad_primitive(board, object->source_index,
                                          object->sub_index);

  case CONDUCTIVE_TRACK:
    return copper_board_ref_track(board, object->source_index);

  case CONDUCTIVE_ARC:
    return copper_board_ref_arc_track(board, object->source_index);

  case CONDUCTIVE_VIA:
    return copper_board_ref_via(board, object->source_index);

  case CONDUCTIVE_ZONE:
    return copper_board_ref_zone_fill(board, object->source_index,
                                      object->sub_index);

  default:
    return (CopperBoardObjectRef){0};
  }
}

static CopperConnectivityStatus copper_connectivity_analyze_impl(
    const Board *board, const CopperConnectivityOptions *options, Arena *arena,
    CopperReport *findings, CopperConnectivityReport *out,
    size_t max_contact_count, CopperConnectivityGraph *graph) {
  if (out)
    memset(out, 0, sizeof(*out));

  if (graph) {
    memset(graph, 0, sizeof(*graph));
    graph->geometry_complete = true;
    graph->contacts_complete = true;
  }
  if (!board || !arena || !out ||
      (options && options->policy_count && !options->policies) ||
      (board->net_count && !board->nets) ||
      (board->pad_count && !board->pads) ||
      (board->track_count && !board->tracks) ||
      (board->via_count && !board->vias) ||
      (board->arc_track_count && !board->arc_tracks) ||
      (board->zone_count && !board->zones))
    return COPPER_CONNECTIVITY_ERR_ARGUMENT;
  if (options) {
    for (size_t i = 0; i < options->policy_count; ++i) {
      if (options->policies[i].purpose < COPPER_NET_PURPOSE_UNSPECIFIED ||
          options->policies[i].purpose > COPPER_NET_PURPOSE_RESERVED)
        return COPPER_CONNECTIVITY_ERR_ARGUMENT;
      for (size_t j = i + 1u; j < options->policy_count; ++j) {
        if (options->policies[i].net_id == options->policies[j].net_id &&
            options->policies[i].purpose != options->policies[j].purpose)
          return COPPER_CONNECTIVITY_ERR_ARGUMENT;
      }
    }
  }
  if (board->net_count > SIZE_MAX / sizeof(*out->nets) ||
      board->pad_count > SIZE_MAX / sizeof(*board->pads) ||
      board->track_count > SIZE_MAX / sizeof(*board->tracks) ||
      board->via_count > SIZE_MAX / sizeof(*board->vias) ||
      board->arc_track_count > SIZE_MAX / sizeof(*board->arc_tracks) ||
      board->zone_count > SIZE_MAX / sizeof(*board->zones))
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  out->nets = (CopperNetConnectivity *)arena_alloc_array(
      arena, sizeof(*out->nets), board->net_count ? board->net_count : 1u);
  if (!out->nets)
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  out->capacity = board->net_count;

  size_t zone_fill_capacity = 0u;
  for (size_t i = 0; i < board->zone_count; ++i) {
    const BoardZone *zone = &board->zones[i];
    if (zone->filled_polygon_count != 0u && !zone->filled_polygons)
      return COPPER_CONNECTIVITY_ERR_ARGUMENT;
    if (zone->filled_polygon_count > SIZE_MAX - zone_fill_capacity)
      return COPPER_CONNECTIVITY_ERR_MEMORY;
    zone_fill_capacity += zone->filled_polygon_count;
  }

  if (graph && max_contact_count > SIZE_MAX / sizeof(*graph->contacts)) {
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  }

  size_t custom_primitive_capacity = 0u;
  for (size_t i = 0; i < board->pad_count; ++i) {
    const BoardPad *pad = &board->pads[i];
    if (pad->custom_primitive_count != 0u && !pad->custom_primitives)
      return COPPER_CONNECTIVITY_ERR_ARGUMENT;
    if (pad->custom_primitive_count > SIZE_MAX - custom_primitive_capacity)
      return COPPER_CONNECTIVITY_ERR_MEMORY;
    custom_primitive_capacity += pad->custom_primitive_count;
  }

  size_t object_capacity = board->pad_count;
  if (object_capacity > SIZE_MAX - custom_primitive_capacity)
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  object_capacity += custom_primitive_capacity;
  if (object_capacity > SIZE_MAX - board->track_count)
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  object_capacity += board->track_count;
  if (object_capacity > SIZE_MAX - board->via_count)
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  object_capacity += board->via_count;
  if (object_capacity > SIZE_MAX - board->arc_track_count)
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  object_capacity += board->arc_track_count;
  if (object_capacity > SIZE_MAX - zone_fill_capacity)
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  object_capacity += zone_fill_capacity;

  if (object_capacity > UINT32_MAX ||
      object_capacity > SIZE_MAX / sizeof(ConductiveObject))
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  ConductiveObject *objects = (ConductiveObject *)arena_alloc_array(
      arena, sizeof(*objects), object_capacity ? object_capacity : 1u);
  uint32_t *parents = (uint32_t *)arena_alloc_array(
      arena, sizeof(*parents), object_capacity ? object_capacity : 1u);
  uint8_t *ranks = (uint8_t *)arena_alloc_array(
      arena, sizeof(*ranks), object_capacity ? object_capacity : 1u);
  size_t *net_unsupported =
      (size_t *)arena_alloc_array(arena, sizeof(*net_unsupported),
                                  board->net_count ? board->net_count : 1u);
  const char **net_unsupported_reason = (const char **)arena_alloc_array(
      arena, sizeof(*net_unsupported_reason),
      board->net_count ? board->net_count : 1u);
  if (!objects || !parents || !ranks || !net_unsupported ||
      !net_unsupported_reason)
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  memset(net_unsupported, 0,
         sizeof(*net_unsupported) * (board->net_count ? board->net_count : 1u));
  memset(net_unsupported_reason, 0,
         sizeof(*net_unsupported_reason) *
             (board->net_count ? board->net_count : 1u));

  size_t object_count = 0;

  for (size_t i = 0; i < board->pad_count; ++i) {
    const BoardPad *pad = &board->pads[i];
    if (pad->net == 0u)
      continue;
    size_t ni = find_net_index(board, pad->net);
    if (ni == SIZE_MAX) {
      ++out->unknown_net_object_count;
      continue;
    }

    ConductiveObject *obj = &objects[object_count];
    memset(obj, 0, sizeof(*obj));
    obj->kind = CONDUCTIVE_PAD;
    obj->source_index = (uint32_t)i;
    obj->net_id = pad->net;
    if (layer_mask_has_copper(pad->layers)) {
      obj->layers = pad->layers;
      if (pad->shape == BOARD_PAD_CUSTOM) {
        BoardPad anchor = *pad;
        anchor.shape = pad->custom_anchor_shape;
        obj->shape_supported = (pad->custom_anchor_shape == BOARD_PAD_RECT ||
                                pad->custom_anchor_shape == BOARD_PAD_CIRCLE) &&
                               copper_board_pad_shape(&anchor, &obj->shape);
        if (!pad->custom_geometry_complete) {
          mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                              "MODEL_INCOMPLETE_CUSTOM_PAD");
          if (obj->shape_supported)
            graph_note_unsupported_object(graph);
        }
      } else {
        obj->shape_supported = copper_board_pad_shape(pad, &obj->shape);
      }
    } else {
      obj->layers = 0u;
      obj->shape_supported = false;
    }
    if (!obj->shape_supported)
      mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                          pad->shape == BOARD_PAD_CUSTOM
                              ? "MODEL_INCOMPLETE_CUSTOM_PAD_ANCHOR"
                              : "MODEL_INCOMPLETE_PAD_GEOMETRY");
    parents[object_count] = (uint32_t)object_count;
    ranks[object_count] = 0u;
    ++object_count;

    if (pad->shape == BOARD_PAD_CUSTOM) {
      for (size_t j = 0; j < pad->custom_primitive_count; ++j) {
        const BoardPadPrimitive *primitive = &pad->custom_primitives[j];
        ConductiveObject *part = &objects[object_count];
        memset(part, 0, sizeof(*part));
        part->kind = CONDUCTIVE_PAD_PRIMITIVE;
        part->source_index = (uint32_t)i;
        part->net_id = pad->net;
        part->layers = pad->layers;
        part->sub_index = (uint32_t)j;

        if (!primitive->geometry_valid) {
          mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                              "MODEL_INCOMPLETE_CUSTOM_PAD_PRIMITIVE");
        } else if (primitive->is_arc) {
          part->shape = primitive->shape;
          part->arc = primitive->shape.as.arc;
          part->arc_radius = primitive->stroke_radius;
          part->is_arc = true;
          part->shape_supported =
              primitive->stroke_radius > 0 &&
              arc_track_aabb(part->arc, part->arc_radius, &part->bounds);
          part->bounds_supported = part->shape_supported;
          if (!part->shape_supported)
            mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                                "MODEL_INCOMPLETE_CUSTOM_PAD_ARC");
        } else {
          part->shape = primitive->shape;
          part->shape_supported = true;
        }
        parents[object_count] = (uint32_t)object_count;
        ranks[object_count] = 0u;
        ++object_count;
      }
    }
  }

  for (size_t i = 0; i < board->arc_track_count; ++i) {
    const BoardArcTrack *arc_track = &board->arc_tracks[i];

    if (arc_track->net == 0u)
      continue;

    size_t ni = find_net_index(board, arc_track->net);

    if (ni == SIZE_MAX) {
      ++out->unknown_net_object_count;
      continue;
    }

    if ((unsigned)arc_track->layer >= BOARD_LAYER_COUNT ||
        !board_layer_is_copper(arc_track->layer) || arc_track->width <= 0 ||
        (arc_track->width & 1) != 0) {

      mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                          "MODEL_INCOMPLETE_ARC_GEOMETRY");
      graph_note_unsupported_object(graph);
      continue;
    }

    G2Arc parsed_arc;

    G2Status arc_status = g2_arc_from_three_points(
        arc_track->start, arc_track->mid, arc_track->end, &parsed_arc);

    if (arc_status != G2_OK) {
      mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                          arc_status == G2_ERR_UNSUPPORTED
                              ? "MODEL_UNSUPPORTED_ARC_CIRCUMCENTER"
                              : "MODEL_INCOMPLETE_ARC_GEOMETRY");
      graph_note_unsupported_object(graph);
      continue;
    }

    ConductiveObject *obj = &objects[object_count];

    memset(obj, 0, sizeof(*obj));

    obj->kind = CONDUCTIVE_ARC;
    obj->source_index = (uint32_t)i;
    obj->net_id = arc_track->net;
    obj->layers = BOARD_LAYER_BIT(arc_track->layer);

    obj->arc = parsed_arc;
    obj->arc_radius = arc_track->width / 2;
    obj->is_arc = true;

    obj->shape_supported =
        arc_track_aabb(parsed_arc, obj->arc_radius, &obj->bounds);

    obj->bounds_supported = obj->shape_supported;

    if (!obj->shape_supported) {
      mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                          "MODEL_INCOMPLETE_ARC_BOUNDS");
      graph_note_unsupported_object(graph);
      continue;
    }

    parents[object_count] = (uint32_t)object_count;
    ranks[object_count] = 0u;

    ++object_count;
  }

  for (size_t i = 0; i < board->track_count; ++i) {
    const BoardTrack *track = &board->tracks[i];
    if (track->net == 0u)
      continue;
    size_t ni = find_net_index(board, track->net);
    if (ni == SIZE_MAX) {
      ++out->unknown_net_object_count;
      continue;
    }
    ConductiveObject *obj = &objects[object_count];
    memset(obj, 0, sizeof(*obj));
    obj->kind = CONDUCTIVE_TRACK;
    obj->source_index = (uint32_t)i;
    obj->net_id = track->net;
    if ((unsigned)track->layer < BOARD_LAYER_COUNT &&
        board_layer_is_copper(track->layer)) {
      obj->layers = BOARD_LAYER_BIT(track->layer);
      obj->shape_supported = track_shape(track, &obj->shape);
    } else {
      obj->layers = 0u;
      obj->shape_supported = false;
    }
    if (!obj->shape_supported)
      mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                          "MODEL_INCOMPLETE_TRACK_GEOMETRY");
    parents[object_count] = (uint32_t)object_count;
    ranks[object_count] = 0;
    ++object_count;
  }

  for (size_t i = 0; i < board->via_count; ++i) {
    const BoardVia *via = &board->vias[i];
    if (via->net == 0u)
      continue;
    size_t ni = find_net_index(board, via->net);
    if (ni == SIZE_MAX) {
      ++out->unknown_net_object_count;
      continue;
    }
    ConductiveObject *obj = &objects[object_count];
    memset(obj, 0, sizeof(*obj));
    obj->kind = CONDUCTIVE_VIA;
    obj->source_index = (uint32_t)i;
    obj->net_id = via->net;
    obj->layers = via_layer_mask(via);
    obj->shape_supported = obj->layers != 0u && via_shape(via, &obj->shape);
    if (!obj->shape_supported)
      mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                          "MODEL_INCOMPLETE_VIA_GEOMETRY");
    parents[object_count] = (uint32_t)object_count;
    ranks[object_count] = 0;
    ++object_count;
  }

  for (size_t i = 0; i < board->zone_count; ++i) {
    const BoardZone *zone = &board->zones[i];
    if (zone->is_keepout || zone->net == 0u)
      continue;

    size_t ni = find_net_index(board, zone->net);
    if (ni == SIZE_MAX) {
      ++out->unknown_net_object_count;
      continue;
    }

    if (zone->filled_polygon_count == 0u || zone->has_legacy_fill_segments) {
      mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                          zone->has_legacy_fill_segments
                              ? "MODEL_UNSUPPORTED_LEGACY_ZONE_FILL"
                              : "MODEL_UNFILLED_ZONE");
      graph_note_unsupported_object(graph);
      continue;
    }

    for (size_t j = 0; j < zone->filled_polygon_count; ++j) {
      const BoardZoneFill *fill = &zone->filled_polygons[j];
      if (!fill->geometry_valid || !board_layer_is_copper(fill->layer) ||
          g2_polygon_validate(fill->polygon) != G2_OK) {
        mark_net_incomplete(net_unsupported, net_unsupported_reason, ni,
                            "MODEL_UNSUPPORTED_ZONE_FILL_GEOMETRY");
        graph_note_unsupported_object(graph);
        continue;
      }

      ConductiveObject *obj = &objects[object_count];
      memset(obj, 0, sizeof(*obj));
      obj->kind = CONDUCTIVE_ZONE;
      obj->source_index = (uint32_t)i;
      obj->sub_index = (uint32_t)j;
      obj->net_id = zone->net;
      obj->layers = BOARD_LAYER_BIT(fill->layer);
      obj->shape.kind = G2_SHAPE_POLYGON;
      obj->shape.as.polygon = fill->polygon;
      obj->shape_supported = true;
      parents[object_count] = (uint32_t)object_count;
      ranks[object_count] = 0u;
      ++object_count;
    }
  }

  /* R5-R9: materialize graph nodes after all conductive objects have been
   * constructed. */
  if (graph) {
    graph->nodes = (CopperConnectivityGraphNode *)arena_alloc_array(
        arena, sizeof(*graph->nodes), object_count ? object_count : 1u);

    graph->contacts =
        max_contact_count
            ? (CopperConnectivityGraphContact *)arena_alloc_array(
                  arena, sizeof(*graph->contacts), max_contact_count)
            : NULL;

    if (!graph->nodes || (max_contact_count && !graph->contacts)) {
      return COPPER_CONNECTIVITY_ERR_MEMORY;
    }

    graph->node_capacity = object_count;
    graph->node_count = object_count;
    graph->contact_capacity = max_contact_count;

    for (size_t i = 0; i < object_count; ++i) {
      CopperConnectivityGraphNode *node = &graph->nodes[i];

      memset(node, 0, sizeof(*node));

      node->object = conductive_object_ref(board, &objects[i]);

      node->net_id = objects[i].net_id;
      node->layer_mask = objects[i].layers;
      node->component_id = UINT32_MAX;

      node->geometry_supported =
          objects[i].shape_supported && objects[i].layers != 0u;

      if (!node->geometry_supported ||
          node->object.kind == COPPER_BOARD_OBJECT_INVALID) {
        graph->geometry_complete = false;

        if (graph->unsupported_object_count != SIZE_MAX)
          ++graph->unsupported_object_count;
      }
    }
  }

  /* BoardDiag.unmodelled_geometry_records also counts non-electrical
   * footprint artwork (text, courtyard graphics, etc.). It is too coarse
   * to invalidate every net. Electrical geometry gaps are marked above at
   * the exact object/net that the connectivity model cannot evaluate. */
  G2Aabb *supported_bounds = (G2Aabb *)arena_alloc_array(
      arena, sizeof(*supported_bounds), object_count ? object_count : 1u);

  size_t *shape_object_ids = (size_t *)arena_alloc_array(
      arena, sizeof(*shape_object_ids), object_count ? object_count : 1u);

  size_t *candidate_ids = (size_t *)arena_alloc_array(
      arena, sizeof(*candidate_ids), object_count ? object_count : 1u);

  if (!supported_bounds || !shape_object_ids || !candidate_ids)
    return COPPER_CONNECTIVITY_ERR_MEMORY;

  size_t supported_shape_count = 0u;
  bool all_supported_bounds_valid = true;

  for (size_t i = 0; i < object_count; ++i) {
    if (!objects[i].shape_supported)
      continue;

    if (!objects[i].is_arc) {
      G2Status bounds_status =
          g2_shape_aabb(objects[i].shape, &objects[i].bounds);

      objects[i].bounds_supported = bounds_status == G2_OK;
    }

    if (!objects[i].bounds_supported) {
      all_supported_bounds_valid = false;
      continue;
    }

    supported_bounds[supported_shape_count] = objects[i].bounds;
    shape_object_ids[supported_shape_count] = i;

    ++supported_shape_count;
  }

  G2Bvh connectivity_bvh = {0};
  bool connectivity_bvh_ready = false;

  if (all_supported_bounds_valid && supported_shape_count > 1u) {
    G2Status bvh_status = g2_bvh_build(
        arena, supported_bounds, supported_shape_count, 4u, &connectivity_bvh);

    if (bvh_status == G2_ERR_MEMORY)
      return COPPER_CONNECTIVITY_ERR_MEMORY;

    connectivity_bvh_ready = bvh_status == G2_OK;
  }

  if (connectivity_bvh_ready) {
    for (size_t shape_i = 0; shape_i < supported_shape_count; ++shape_i) {

      size_t candidate_count = 0u;

      G2Status query_status =
          g2_bvh_query(&connectivity_bvh, supported_bounds[shape_i],
                       candidate_ids, supported_shape_count, &candidate_count);

      if (query_status != G2_OK)
        return query_status == G2_ERR_MEMORY ? COPPER_CONNECTIVITY_ERR_MEMORY
                                             : COPPER_CONNECTIVITY_ERR_GEOMETRY;

      size_t object_i = shape_object_ids[shape_i];

      for (size_t ci = 0; ci < candidate_count; ++ci) {
        size_t shape_j = candidate_ids[ci];

        if (shape_j <= shape_i)
          continue;

        size_t object_j = shape_object_ids[shape_j];

        CopperConnectivityStatus pair_status = connect_intersecting_pair(
            board, objects, parents, ranks, graph, net_unsupported,
            net_unsupported_reason, object_i, object_j);

        if (pair_status != COPPER_CONNECTIVITY_OK)
          return pair_status;
      }
    }
  }

  if (!connectivity_bvh_ready) {
    /* Conservative exact fallback when BVH bounds cannot be used. */
    for (size_t i = 0; i < object_count; ++i) {
      if (!objects[i].shape_supported)
        continue;

      for (size_t j = i + 1u; j < object_count; ++j) {
        if (!objects[j].shape_supported)
          continue;

        CopperConnectivityStatus pair_status = connect_intersecting_pair(
            board, objects, parents, ranks, graph, net_unsupported,
            net_unsupported_reason, i, j);

        if (pair_status != COPPER_CONNECTIVITY_OK)
          return pair_status;
      }
    }
  }

  if (graph) {

    uint32_t *minimum_by_root = (uint32_t *)arena_alloc_array(
        arena, sizeof(*minimum_by_root), object_count ? object_count : 1u);

    if (!minimum_by_root)
      return COPPER_CONNECTIVITY_ERR_MEMORY;

    for (size_t i = 0; i < object_count; ++i)
      minimum_by_root[i] = UINT32_MAX;

    /*
     * Find the minimum original object index
     * for every union-find component.
     */
    for (size_t i = 0; i < object_count; ++i) {

      uint32_t root = root_find(parents, (uint32_t)i);

      if ((uint32_t)i < minimum_by_root[root])
        minimum_by_root[root] = (uint32_t)i;
    }

    /*
     * Assign deterministic snapshot-local IDs.
     */
    for (size_t i = 0; i < object_count; ++i) {

      uint32_t root = root_find(parents, (uint32_t)i);

      graph->nodes[i].component_id = minimum_by_root[root];
    }
  }

  size_t *pad_root_marks = (size_t *)arena_alloc_array(
      arena, sizeof(*pad_root_marks), object_count ? object_count : 1u);
  size_t *all_root_marks = (size_t *)arena_alloc_array(
      arena, sizeof(*all_root_marks), object_count ? object_count : 1u);
  if (!pad_root_marks || !all_root_marks)
    return COPPER_CONNECTIVITY_ERR_MEMORY;
  memset(pad_root_marks, 0,
         sizeof(*pad_root_marks) * (object_count ? object_count : 1u));
  memset(all_root_marks, 0,
         sizeof(*all_root_marks) * (object_count ? object_count : 1u));

  for (size_t ni = 0; ni < board->net_count; ++ni) {
    const BoardNet *board_net = &board->nets[ni];
    if (board_net->id == 0u)
      continue;
    if (out->count >= out->capacity)
      return COPPER_CONNECTIVITY_ERR_CAPACITY;
    CopperNetConnectivity net;
    memset(&net, 0, sizeof(net));
    net.net_id = board_net->id;
    net.net_name = board_net->name;
    net.reason_code = "NET_CONNECTED";
    net.status = REPORT_PASS;
    net.unsupported_objects = net_unsupported[ni];

    size_t pad_root_count = 0, all_root_count = 0;
    size_t root_mark = ni + 1u;
    for (size_t oi = 0; oi < object_count; ++oi) {
      if (objects[oi].net_id != net.net_id)
        continue;
      ++net.conductor_count;
      uint32_t root = root_find(parents, (uint32_t)oi);
      if (all_root_marks[root] != root_mark) {
        all_root_marks[root] = root_mark;
        ++all_root_count;
      }
      if (objects[oi].kind == CONDUCTIVE_PAD) {
        ++net.pad_count;
        if (pad_root_marks[root] != root_mark) {
          pad_root_marks[root] = root_mark;
          ++pad_root_count;
        }
      }
    }
    net.connected_components = all_root_count;
    net.pad_components = pad_root_count;
    net.orphan_conductor_components =
        all_root_count >= pad_root_count ? all_root_count - pad_root_count : 0u;

    bool warning = false;
    if (net_unsupported[ni] != 0u) {
      net.status = REPORT_UNVERIFIED;
      net.reason_code = net_unsupported_reason[ni]
                            ? net_unsupported_reason[ni]
                            : "MODEL_INCOMPLETE_GEOMETRY";
    } else if (net.pad_count == 0u) {
      net.status = REPORT_INVALID_INPUT;
      net.reason_code = "NET_HAS_NO_PHYSICAL_PADS";
    } else if (net.pad_components > 1u) {
      net.status = REPORT_FAIL;
      net.reason_code = "NET_HAS_MULTIPLE_COPPER_ISLANDS";
    } else if (net.orphan_conductor_components != 0u) {
      /* A permissive singleton policy only permits one isolated pad
       * endpoint. It must not hide disconnected copper assigned to the
       * same net. */
      net.status = REPORT_FAIL;
      net.reason_code = "NET_HAS_ORPHAN_COPPER_ISLAND";
    } else if (net.pad_count == 1u) {
      CopperNetPurpose purpose = net_purpose(options, net.net_id);
      if (purpose == COPPER_NET_PURPOSE_TEST_POINT ||
          purpose == COPPER_NET_PURPOSE_RESERVED) {
        net.status = REPORT_PASS;
        net.reason_code = purpose == COPPER_NET_PURPOSE_TEST_POINT
                              ? "SINGLE_ENDPOINT_TEST_POINT_ALLOWED"
                              : "SINGLE_ENDPOINT_RESERVED";
        warning = true;
      } else if (purpose == COPPER_NET_PURPOSE_FUNCTIONAL ||
                 purpose == COPPER_NET_PURPOSE_POWER) {
        net.status = REPORT_FAIL;
        net.reason_code = "SINGLE_ENDPOINT_FORBIDDEN_FOR_FUNCTIONAL_NET";
      } else {
        net.status = REPORT_UNVERIFIED;
        net.reason_code = "SINGLE_ENDPOINT_PURPOSE_UNSPECIFIED";
      }
    }

    out->nets[out->count++] = net;
    count_result(out, &net, warning);
    if (!append_finding(findings, arena, &net, warning))
      return COPPER_CONNECTIVITY_ERR_CAPACITY;
  }
  if (out->unknown_net_object_count != 0u) {
    ReportFinding finding;
    memset(&finding, 0, sizeof(finding));
    finding.status = REPORT_INVALID_INPUT;
    finding.reason_code = "OBJECT_REFERENCES_UNKNOWN_NET";
    finding.rule_id = "connectivity.net_reference";
    finding.kind = "net_reference";
    finding.object = "board";
    finding.object_index = SIZE_MAX;
    if (findings && !report_add(findings, &finding))
      return COPPER_CONNECTIVITY_ERR_CAPACITY;
    ++out->invalid_input_count;
  }

  if (graph) {

    for (size_t ni = 0; ni < board->net_count; ++ni) {

      if (net_unsupported[ni] != 0u) {
        graph->geometry_complete = false;
        break;
      }
    }

    if (out->unknown_net_object_count != 0u)
      graph->geometry_complete = false;

    graph->complete = graph->geometry_complete && graph->contacts_complete;
  }
  return COPPER_CONNECTIVITY_OK;
}

CopperConnectivityStatus copper_connectivity_analyze(
    const Board *board, const CopperConnectivityOptions *options, Arena *arena,
    CopperReport *findings, CopperConnectivityReport *out) {

  return copper_connectivity_analyze_impl(board, options, arena, findings, out,
                                          0u, NULL);
}

CopperConnectivityStatus copper_connectivity_analyze_with_graph(
    const Board *board, const CopperConnectivityOptions *options, Arena *arena,
    CopperReport *findings, CopperConnectivityReport *out,
    size_t max_contact_count, CopperConnectivityGraph *graph) {

  if (!graph)
    return COPPER_CONNECTIVITY_ERR_ARGUMENT;

  return copper_connectivity_analyze_impl(board, options, arena, findings, out,
                                          max_contact_count, graph);
}
