#include "router.h"
#include "connectivity.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define ROUTER_INF UINT64_MAX
#define ROUTER_NO_NODE SIZE_MAX

typedef struct {
  size_t *nodes;
  size_t *position;
  size_t count;
  const uint64_t *g;
  const uint64_t *h;
} MinHeap;

static uint64_t sat_add(uint64_t a, uint64_t b) {
  return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static bool route_congestion_map_valid(
    const CopperRouteCongestionMap *map)
{
  if (!map)
    return true;
  if (!map->history || map->grid_pitch_nm <= 0 ||
      map->columns == 0u || map->rows == 0u ||
      map->layer_count <= (size_t)BOARD_LAYER_B_CU ||
      map->layer_count > BOARD_LAYER_COUNT ||
      map->columns > SIZE_MAX / map->rows)
    return false;
  size_t cells = map->columns * map->rows;
  if (map->layer_stride < cells ||
      map->layer_count > SIZE_MAX / map->layer_stride)
    return false;
  return true;
}

static uint32_t route_congestion_usage(
    const CopperRouteCongestionMap *map,
    G2Point point,
    BoardLayer layer)
{
  if (!map || !map->history ||
      (unsigned)layer >= map->layer_count ||
      point.x < map->origin.x || point.y < map->origin.y)
    return 0u;

  uint64_t dx = (uint64_t)(point.x - map->origin.x);
  uint64_t dy = (uint64_t)(point.y - map->origin.y);
  uint64_t column = dx / (uint64_t)map->grid_pitch_nm;
  uint64_t row = dy / (uint64_t)map->grid_pitch_nm;

  if (column >= map->columns || row >= map->rows)
    return 0u;

  size_t cell = (size_t)row * map->columns + (size_t)column;
  size_t index = (size_t)layer * map->layer_stride + cell;
  return map->history[index];
}

static uint64_t route_congestion_cost(
    const CopperRouteCongestionMap *map,
    G2Point point,
    BoardLayer layer,
    uint64_t penalty_per_use)
{
  if (penalty_per_use == 0u)
    return 0u;
  uint64_t usage = route_congestion_usage(map, point, layer);
  if (usage != 0u && penalty_per_use > UINT64_MAX / usage)
    return UINT64_MAX;
  return usage * penalty_per_use;
}

static bool heap_less(const MinHeap *h, size_t a, size_t b) {
  uint64_t fa = sat_add(h->g[a], h->h ? h->h[a] : 0);
  uint64_t fb = sat_add(h->g[b], h->h ? h->h[b] : 0);
  return fa < fb ||
         (fa == fb && (h->g[a] < h->g[b] || (h->g[a] == h->g[b] && a < b)));
}
static void heap_swap(MinHeap *h, size_t a, size_t b) {
  size_t t = h->nodes[a];
  h->nodes[a] = h->nodes[b];
  h->nodes[b] = t;
  h->position[h->nodes[a]] = a;
  h->position[h->nodes[b]] = b;
}
static void heap_up(MinHeap *h, size_t i) {
  while (i) {
    size_t p = (i - 1) / 2;
    if (!heap_less(h, h->nodes[i], h->nodes[p]))
      break;
    heap_swap(h, i, p);
    i = p;
  }
}
static void heap_down(MinHeap *h, size_t i) {
  for (;;) {
    size_t l = i * 2 + 1, r = l + 1, m = i;
    if (l < h->count && heap_less(h, h->nodes[l], h->nodes[m]))
      m = l;
    if (r < h->count && heap_less(h, h->nodes[r], h->nodes[m]))
      m = r;
    if (m == i)
      break;
    heap_swap(h, i, m);
    i = m;
  }
}
static void heap_insert_or_decrease(MinHeap *h, size_t node) {
  size_t p = h->position[node];
  if (p == ROUTER_NO_NODE) {
    p = h->count++;
    h->nodes[p] = node;
    h->position[node] = p;
  }
  heap_up(h, p);
}

static RouterStatus route_plan_append_path(
    Board *staged, BoardTrack *track_storage, size_t track_capacity,
    size_t *track_count, BoardVia *via_storage, size_t via_capacity,
    size_t *via_count, const RouterResult *route, uint32_t net_id,
    BoardLayer layer, G2Nm width_nm, G2Nm via_size, G2Nm via_drill) {
  if (!route || !route->points || route->point_count < 2u || !net_id ||
      width_nm <= 0)
    return ROUTER_ERR_ARGUMENT;
  size_t nt = 0, nv = 0;
  for (size_t i = 0; i + 1 < route->point_count; ++i) {
    G2Point a = route->points[i], b = route->points[i + 1];
    BoardLayer la = route->point_layers ? route->point_layers[i] : layer;
    BoardLayer lb = route->point_layers ? route->point_layers[i + 1] : layer;
    bool same = a.x == b.x && a.y == b.y;
    if (a.x < -G2_COORD_MAX_NM || a.x > G2_COORD_MAX_NM ||
        a.y < -G2_COORD_MAX_NM || a.y > G2_COORD_MAX_NM ||
        b.x < -G2_COORD_MAX_NM || b.x > G2_COORD_MAX_NM ||
        b.y < -G2_COORD_MAX_NM || b.y > G2_COORD_MAX_NM || (same != (la != lb)))
      return ROUTER_ERR_GEOMETRY;
    if (same)
      ++nv;
    else
      ++nt;
  }
  if (*track_count > track_capacity || nt > track_capacity - *track_count ||
      *via_count > via_capacity || nv > via_capacity - *via_count)
    return ROUTER_ERR_LIMIT;
  if (nv && (!via_storage || via_drill <= 0 || via_size <= via_drill))
    return ROUTER_ERR_ARGUMENT;
  for (size_t i = 0; i + 1 < route->point_count; ++i) {
    G2Point a = route->points[i], b = route->points[i + 1];
    BoardLayer la = route->point_layers ? route->point_layers[i] : layer;
    BoardLayer lb = route->point_layers ? route->point_layers[i + 1] : layer;
    if (la != lb) {
      BoardVia *v = &via_storage[(*via_count)++];
      memset(v, 0, sizeof(*v));
      v->pos = a;
      v->size = via_size;
      v->drill = via_drill;
      v->from = BOARD_LAYER_F_CU;
      v->to = BOARD_LAYER_B_CU;
      v->net = net_id;
      v->plated = true;
      v->type = BOARD_VIA_THROUGH;
    } else {
      BoardTrack *t = &track_storage[(*track_count)++];
      memset(t, 0, sizeof(*t));
      t->a = a;
      t->b = b;
      t->width = width_nm;
      t->layer = la;
      t->net = net_id;
    }
  }
  staged->tracks = track_storage;
  staged->track_count = *track_count;
  if (via_storage) {
    staged->vias = via_storage;
    staged->via_count = *via_count;
  }
  return ROUTER_OK;
}

static size_t heap_pop(MinHeap *h) {
  size_t result = h->nodes[0];
  h->position[result] = ROUTER_NO_NODE;
  --h->count;
  if (h->count) {
    h->nodes[0] = h->nodes[h->count];
    h->position[h->nodes[0]] = 0;
    heap_down(h, 0);
  }
  return result;
}
static uint64_t octile(size_t ax, size_t ay, size_t bx, size_t by) {
  size_t dx = ax > bx ? ax - bx : bx - ax;
  size_t dy = ay > by ? ay - by : by - ay;
  size_t mn = dx < dy ? dx : dy, mx = dx > dy ? dx : dy;
  if (mx > UINT64_MAX / 10)
    return UINT64_MAX;
  return (uint64_t)mn * 14 + (uint64_t)(mx - mn) * 10;
}
static bool add_checked(G2Nm a, G2Nm b, G2Nm *out) {
  if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    return false;
  *out = a + b;
  return true;
}
static bool sub_checked(G2Nm a, G2Nm b, G2Nm *out) {
  if (b == INT64_MIN)
    return false;
  return add_checked(a, -b, out);
}
static bool ceil_half_positive(G2Nm value, G2Nm *out) {
  if (out == NULL || value < 0)
    return false;
  *out = value / 2 + value % 2;
  return true;
}
static bool segment_box(G2Point a, G2Point b, G2Nm expand, G2Aabb *out) {
  if (out == NULL || expand < 0)
    return false;
  out->min.x = a.x < b.x ? a.x : b.x;
  out->min.y = a.y < b.y ? a.y : b.y;
  out->max.x = a.x > b.x ? a.x : b.x;
  out->max.y = a.y > b.y ? a.y : b.y;
  return sub_checked(out->min.x, expand, &out->min.x) &&
         sub_checked(out->min.y, expand, &out->min.y) &&
         add_checked(out->max.x, expand, &out->max.x) &&
         add_checked(out->max.y, expand, &out->max.y);
}
static bool layer_mask_has(BoardLayerMask m, BoardLayer l) {
  return (unsigned)l < 64 && (m & BOARD_LAYER_BIT(l)) != 0;
}
static bool via_on_layer(const BoardVia *v, BoardLayer l) {
  if (v->from == l || v->to == l)
    return true;
  return board_layer_is_copper(l) && board_layer_is_copper(v->from) &&
         board_layer_is_copper(v->to) &&
         ((v->from < v->to && l > v->from && l < v->to) ||
          (v->to < v->from && l > v->to && l < v->from));
}

static bool route_zone_on_layer(const BoardZone *zone, BoardLayer layer) {
  if (!zone)
    return false;

  if (zone->layers != 0u)
    return layer_mask_has(zone->layers, layer);

  return zone->layer == layer;
}

static bool route_zone_outline(const Board *board, const BoardZone *zone,
                               G2Polygon *out) {
  if (!board || !zone || !out || !board->zone_pts || zone->pt_count < 3u ||
      zone->first_pt > board->zone_pt_count ||
      zone->pt_count > board->zone_pt_count - zone->first_pt)
    return false;

  out->vertices = &board->zone_pts[zone->first_pt];
  out->count = zone->pt_count;

  return g2_polygon_validate(*out) == G2_OK;
}

/*
 * Conservative routing interaction with copper zones:
 *
 * - Same-net copper zones are traversable.
 * - Foreign/unassigned-net copper zones are obstacles.
 * - Valid filled polygons provide the actual obstacle geometry.
 * - Missing/legacy fill falls back to the complete zone outline.
 * - Track keepouts block tracks only when tracks/copper are forbidden.
 *
 * This is geometric verification only. The PCB resistance network
 * still reports conductive zones as electrically UNVERIFIED.
 */
static bool route_segment_zone_clear(const Board *board, const BoardZone *zone,
                                     G2Point a, G2Point b,
                                     const RouterOptions *options, char *why,
                                     size_t why_capacity) {
  if (!board || !zone || !options)
    return false;

  if (!route_zone_on_layer(zone, options->layer))
    return true;

  bool keepout_blocks_tracks =
      zone->is_keepout && (zone->no_tracks || zone->no_copper);

  bool foreign_copper_zone = !zone->is_keepout && zone->net != options->net;

  if (!keepout_blocks_tracks && !foreign_copper_zone)
    return true;

  G2Nm clearance = options->clearance_nm;

  if (zone->clearance >= 0 && zone->clearance > clearance)
    clearance = zone->clearance;

  if (board->rules.min_clearance >= 0 && board->rules.min_clearance > clearance)
    clearance = board->rules.min_clearance;

  G2Nm half_width = 0;
  G2Nm threshold = 0;

  if (!ceil_half_positive(options->trace_width_nm, &half_width) ||
      !add_checked(half_width, clearance, &threshold)) {

    if (why && why_capacity)
      (void)snprintf(why, why_capacity, "zone clearance expansion overflow");

    return false;
  }

  /* Track keepout: use its complete outline. */
  if (keepout_blocks_tracks) {
    G2Polygon outline;

    if (!route_zone_outline(board, zone, &outline)) {
      if (why && why_capacity)
        (void)snprintf(why, why_capacity,
                       "track keepout outline is missing or invalid");

      return false;
    }

    G2Order order;

    if (g2_compare_segment_polygon_distance(a, b, outline, threshold, &order) !=
        G2_OK) {

      if (why && why_capacity)
        (void)snprintf(why, why_capacity,
                       "track keepout distance could not be verified");

      return false;
    }

    return order != G2_ORDER_LESS;
  }

  /*
   * Foreign copper zone:
   * Prefer actual final fill polygons when available.
   */
  bool have_fill_on_layer = false;
  bool fill_geometry_complete = true;

  if (zone->filled_polygon_count != 0u && !zone->filled_polygons) {
    fill_geometry_complete = false;
  }

  for (size_t i = 0; i < zone->filled_polygon_count && zone->filled_polygons;
       ++i) {

    const BoardZoneFill *fill = &zone->filled_polygons[i];

    if (fill->layer != options->layer)
      continue;

    have_fill_on_layer = true;

    if (!fill->geometry_valid || g2_polygon_validate(fill->polygon) != G2_OK) {

      fill_geometry_complete = false;
      continue;
    }

    G2Order order;

    if (g2_compare_segment_polygon_distance(a, b, fill->polygon, threshold,
                                            &order) != G2_OK) {

      fill_geometry_complete = false;
      continue;
    }

    if (order == G2_ORDER_LESS)
      return false;
  }

  if (have_fill_on_layer && fill_geometry_complete)
    return true;

  /*
   * Missing, legacy or incomplete fill:
   * conservatively block the complete zone outline.
   */
  G2Polygon outline;

  if (!route_zone_outline(board, zone, &outline)) {
    if (why && why_capacity)
      (void)snprintf(
          why, why_capacity,
          "foreign copper zone has incomplete fill and no valid outline");

    return false;
  }

  G2Order order;

  if (g2_compare_segment_polygon_distance(a, b, outline, threshold, &order) !=
      G2_OK) {

    if (why && why_capacity)
      (void)snprintf(why, why_capacity,
                     "foreign copper zone outline distance is unverified");

    return false;
  }

  return order != G2_ORDER_LESS;
}

static bool segment_clear(const Board *b, G2Point a, G2Point z,
                          const RouterOptions *o, const G2Bvh *track_bvh,
                          const size_t *track_ids, size_t track_count,
                          size_t *scratch, char *why, size_t why_cap) {
  if (track_bvh && track_count) {
    G2Aabb query;
    size_t found = 0;
    if (!segment_box(a, z, 0, &query) ||
        g2_bvh_query(track_bvh, query, scratch, track_count, &found) != G2_OK)
      return false;
    for (size_t k = 0; k < found; ++k) {
      const BoardTrack *t = &b->tracks[track_ids[scratch[k]]];
      if (t->net == o->net)
        continue;
      G2Nm threshold = (t->width / 2 + t->width % 2) +
                       (o->trace_width_nm / 2 + o->trace_width_nm % 2) +
                       o->clearance_nm;
      G2Order order;
      if (g2_compare_segment_segment_distance(a, z, t->a, t->b, threshold,
                                              &order) != G2_OK)
        return false;
      if (order == G2_ORDER_LESS)
        return false;
    }
  }
  if (!track_bvh) {
    for (size_t i = 0; i < b->track_count; ++i) {
      const BoardTrack *t = &b->tracks[i];
      if (t->layer != o->layer || t->net == o->net)
        continue;
      G2Order order;
      G2Nm threshold = t->width / 2 + t->width % 2 + o->trace_width_nm / 2 +
                       o->trace_width_nm % 2 + o->clearance_nm;
      G2Aabb tb, qb;
      if (!segment_box(t->a, t->b, threshold, &tb) ||
          !segment_box(a, z, 0, &qb))
        return false;
      if (qb.max.x < tb.min.x || qb.min.x > tb.max.x || qb.max.y < tb.min.y ||
          qb.min.y > tb.max.y)
        continue;
      if (g2_compare_segment_segment_distance(a, z, t->a, t->b, threshold,
                                              &order) != G2_OK ||
          order == G2_ORDER_LESS)
        return false;
    }
  }
  for (size_t i = 0; i < b->pad_count; ++i) {
    const BoardPad *p = &b->pads[i];
    if (p->type != BOARD_PAD_NPTH &&
        (!layer_mask_has(p->layers, o->layer) || p->net == o->net))
      continue;
    if (p->shape == BOARD_PAD_CUSTOM) {
      (void)snprintf(why, why_cap,
                     "custom pad shape blocks routing verification");
      return false;
    }
    G2Aabb box;
    G2Order order;
    G2Nm clearance =
        p->clearance > o->clearance_nm ? p->clearance : o->clearance_nm;
    G2Nm threshold = o->trace_width_nm / 2 + o->trace_width_nm % 2 + clearance;
    if (board_pad_aabb(p, &box) != BOARD_OK)
      return false;
    G2Aabb query;
    if (!segment_box(a, z, threshold, &query))
      return false;
    if (query.max.x < box.min.x || query.min.x > box.max.x ||
        query.max.y < box.min.y || query.min.y > box.max.y)
      continue;
    G2Shape shape, segment = {0};
    segment.kind = G2_SHAPE_SEGMENT;
    segment.as.segment.a = a;
    segment.as.segment.b = z;
    if (p->type != BOARD_PAD_NPTH && copper_board_pad_shape(p, &shape)) {
      if (g2_compare_shape_distance(segment, shape, threshold, &order) != G2_OK)
        return false;
    } else if (g2_compare_segment_aabb_distance(a, z, box, threshold, &order) !=
               G2_OK)
      return false;
    if (order == G2_ORDER_LESS)
      return false;
  }
  for (size_t i = 0; i < b->via_count; ++i) {
    const BoardVia *v = &b->vias[i];
    if (!via_on_layer(v, o->layer) || v->net == o->net)
      continue;
    G2Circle c = {v->pos, v->size / 2 + v->size % 2};
    G2Order order;
    if (g2_compare_segment_circle_distance(
            a, z, c,
            o->trace_width_nm / 2 + o->trace_width_nm % 2 + o->clearance_nm,
            &order) != G2_OK)
      return false;
    if (order == G2_ORDER_LESS)
      return false;
  }
  for (size_t i = 0; i < b->zone_count; ++i) {
    if (!route_segment_zone_clear(b, &b->zones[i], a, z, o, why, why_cap))
      return false;
  }
  return true;
}
static RouterStatus fail(RouterResult *r, RouterStatus s, const char *m) {
  if (r) {
    r->status = s;
    (void)snprintf(r->message, sizeof(r->message), "%s", m ? m : "");
  }
  return s;
}

RouterStatus copper_route_astar(const Board *b, G2Point start, G2Point goal,
                                const RouterOptions *o, Arena *arena,
                                RouterResult *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (!b || !o || !arena || !out || o->grid_pitch_nm <= 0 ||
      o->trace_width_nm <= 0 || o->trace_width_nm > G2_COORD_MAX_NM ||
      o->clearance_nm < 0 || o->edge_clearance_nm < 0 || o->max_cells == 0 ||
      !board_layer_is_copper(o->layer) || o->net == 0 ||
      (b->net_count && !b->nets) || (b->pad_count && !b->pads) ||
      (b->track_count && !b->tracks) || (b->via_count && !b->vias) ||
      (b->arc_track_count && !b->arc_tracks) || (b->zone_count && !b->zones) ||
      (b->edge_count && !b->edges) || (b->zone_pt_count && !b->zone_pts) ||
      (b->edge_pt_count && !b->edge_pts) ||
      !route_congestion_map_valid(o->congestion_map))
    return fail(
        out, ROUTER_ERR_ARGUMENT,
        "invalid router arguments (board arrays, grid, widths or target net)");
  if (!board_net_by_id(b, o->net))
    return fail(out, ROUTER_ERR_ARGUMENT,
                "target net ID is not present on the board");
  if (b->arc_track_count)
    return fail(out, ROUTER_ERR_UNVERIFIED,
                "arc tracks are not yet included in router collision geometry");
  for (size_t i = 0; i < b->edge_count; ++i)
    if (b->edges[i].kind != BOARD_EDGE_RECT)
      return fail(out, ROUTER_ERR_UNVERIFIED,
                  "A* currently requires a rectangular Edge.Cuts outline");
  if (b->edge_count != 1)
    return fail(
        out, ROUTER_ERR_UNVERIFIED,
        "A* currently requires exactly one rectangular Edge.Cuts outline");

  G2Nm margin = 0;
  if (!ceil_half_positive(o->trace_width_nm, &margin) ||
      !add_checked(margin, o->clearance_nm, &margin) ||
      !add_checked(margin, o->edge_clearance_nm, &margin))
    return fail(out, ROUTER_ERR_RANGE, "edge margin overflow");
  G2Aabb bounds;
  if (board_bounds(b, &bounds) != BOARD_OK)
    return fail(out, ROUTER_ERR_GEOMETRY, "cannot calculate board bounds");
  G2Nm minx, miny, maxx, maxy;
  if (!add_checked(bounds.min.x, margin, &minx) ||
      !add_checked(bounds.min.y, margin, &miny) ||
      !sub_checked(bounds.max.x, margin, &maxx) ||
      !sub_checked(bounds.max.y, margin, &maxy) || maxx <= minx || maxy <= miny)
    return fail(out, ROUTER_ERR_RANGE,
                "no routable board interior remains after edge clearance");
  uint64_t nx64 = (uint64_t)((maxx - minx) / o->grid_pitch_nm) + 1;
  uint64_t ny64 = (uint64_t)((maxy - miny) / o->grid_pitch_nm) + 1;
  if (nx64 == 0 || ny64 == 0 || nx64 > SIZE_MAX || ny64 > SIZE_MAX ||
      nx64 > UINT64_MAX / ny64 || nx64 * ny64 > o->max_cells ||
      nx64 * ny64 > SIZE_MAX)
    return fail(out, ROUTER_ERR_RANGE, "grid exceeds configured max_cells");
  size_t nx = (size_t)nx64, ny = (size_t)ny64, count = nx * ny;
  if (start.x < minx || start.x > maxx || start.y < miny || start.y > maxy ||
      goal.x < minx || goal.x > maxx || goal.y < miny || goal.y > maxy)
    return fail(out, ROUTER_ERR_RANGE,
                "start or goal lies outside routable board interior");
  size_t sx =
      (size_t)(((start.x - minx) + o->grid_pitch_nm / 2) / o->grid_pitch_nm);
  size_t sy =
      (size_t)(((start.y - miny) + o->grid_pitch_nm / 2) / o->grid_pitch_nm);
  size_t gx =
      (size_t)(((goal.x - minx) + o->grid_pitch_nm / 2) / o->grid_pitch_nm);
  size_t gy =
      (size_t)(((goal.y - miny) + o->grid_pitch_nm / 2) / o->grid_pitch_nm);
  if (sx >= nx)
    sx = nx - 1;
  if (gx >= nx)
    gx = nx - 1;
  if (sy >= ny)
    sy = ny - 1;
  if (gy >= ny)
    gy = ny - 1;
  size_t source = sy * nx + sx, target = gy * nx + gx;

  size_t tc = 0;
  for (size_t i = 0; i < b->track_count; ++i)
    if (b->tracks[i].layer == o->layer && b->tracks[i].net != o->net)
      ++tc;
  G2Bvh bvh = {0};
  size_t *track_ids = NULL;
  if (tc) {
    G2Aabb *tb = arena_alloc_array(arena, sizeof(*tb), tc);
    track_ids = arena_alloc_array(arena, sizeof(*track_ids), tc);
    if (!tb || !track_ids)
      return fail(out, ROUTER_ERR_MEMORY, "track BVH allocation failed");
    size_t k = 0;
    for (size_t i = 0; i < b->track_count; ++i) {
      const BoardTrack *t = &b->tracks[i];
      if (t->layer != o->layer || t->net == o->net)
        continue;
      G2Nm track_half = 0, route_half = 0, ex = 0;
      if (!ceil_half_positive(t->width, &track_half) ||
          !ceil_half_positive(o->trace_width_nm, &route_half) ||
          !add_checked(track_half, route_half, &ex) ||
          !add_checked(ex, o->clearance_nm, &ex) ||
          !segment_box(t->a, t->b, ex, &tb[k]))
        return fail(out, ROUTER_ERR_RANGE,
                    "track BVH expansion overflows or has invalid width");
      track_ids[k++] = i;
    }
    if (g2_bvh_build(arena, tb, tc, 4, &bvh) != G2_OK)
      return fail(out, ROUTER_ERR_GEOMETRY, "track BVH construction failed");
  }
  uint64_t *gcost = arena_alloc_array(arena, sizeof(*gcost), count);
  uint64_t *heur = arena_alloc_array(arena, sizeof(*heur), count);
  size_t *parent = arena_alloc_array(arena, sizeof(*parent), count);
  size_t *heap_nodes = arena_alloc_array(arena, sizeof(*heap_nodes), count);
  size_t *heap_pos = arena_alloc_array(arena, sizeof(*heap_pos), count);
  uint8_t *closed = arena_alloc_array(arena, sizeof(*closed), count);
  size_t *scratch = tc ? arena_alloc_array(arena, sizeof(*scratch), tc) : NULL;
  if (!gcost || !heur || !parent || !heap_nodes || !heap_pos || !closed ||
      (tc && !scratch))
    return fail(out, ROUTER_ERR_MEMORY, "A* workspace allocation failed");
  for (size_t y = 0; y < ny; ++y)
    for (size_t x = 0; x < nx; ++x) {
      size_t id = y * nx + x;
      gcost[id] = ROUTER_INF;
      parent[id] = ROUTER_NO_NODE;
      heap_pos[id] = ROUTER_NO_NODE;
      closed[id] = 0;
      heur[id] = octile(x, y, gx, gy);
    }
  MinHeap heap = {heap_nodes, heap_pos, 0, gcost, heur};
  gcost[source] = 0;
  heap_insert_or_decrease(&heap, source);
  static const int8_t dx[8] = {1, 0, -1, 0, 1, -1, -1, 1};
  static const int8_t dy[8] = {0, 1, 0, -1, 1, 1, -1, -1};
  bool reached = false;
  char why[160] = "";
  while (heap.count) {
    size_t cur = heap_pop(&heap);

    if (closed[cur])
      continue;

    if (o->max_expanded_nodes != 0u &&
        out->expanded_nodes >= o->max_expanded_nodes) {

      return fail(out, ROUTER_ERR_LIMIT, "A* node expansion budget exhausted");
    }

    closed[cur] = 1u;
    ++out->expanded_nodes;
    if (cur == target) {
      reached = true;
      break;
    }
    size_t cx = cur % nx, cy = cur / nx;
    G2Point cp = {minx + (G2Nm)cx * o->grid_pitch_nm,
                  miny + (G2Nm)cy * o->grid_pitch_nm};
    for (size_t d = 0; d < 8; ++d) {
      int64_t qx = (int64_t)cx + dx[d], qy = (int64_t)cy + dy[d];
      if (qx < 0 || qy < 0 || (uint64_t)qx >= nx || (uint64_t)qy >= ny)
        continue;
      size_t q = (size_t)qy * nx + (size_t)qx;
      if (closed[q])
        continue;
      G2Point qp = {minx + qx * o->grid_pitch_nm, miny + qy * o->grid_pitch_nm};
      why[0] = '\0';
      if (!segment_clear(b, cp, qp, o, tc ? &bvh : NULL, track_ids, tc, scratch,
                         why, sizeof(why))) {
        if (why[0])
          return fail(out, ROUTER_ERR_UNVERIFIED, why);
        continue;
      }
      uint64_t step = (dx[d] && dy[d]) ? 14 : 10;
      step = sat_add(
          step, route_congestion_cost(o->congestion_map, qp, o->layer,
                                      o->congestion_penalty));
      uint64_t tentative = sat_add(gcost[cur], step);
      if (tentative < gcost[q]) {
        gcost[q] = tentative;
        parent[q] = cur;
        heap_insert_or_decrease(&heap, q);
      }
    }
  }
  if (!reached)
    return fail(out, ROUTER_ERR_NO_PATH,
                "no path exists on the configured grid");
  G2Point first_grid = {minx + (G2Nm)sx * o->grid_pitch_nm,
                        miny + (G2Nm)sy * o->grid_pitch_nm};
  G2Point last_grid = {minx + (G2Nm)gx * o->grid_pitch_nm,
                       miny + (G2Nm)gy * o->grid_pitch_nm};
  if (!segment_clear(b, start, first_grid, o, tc ? &bvh : NULL, track_ids, tc,
                     scratch, why, sizeof(why)) ||
      !segment_clear(b, last_grid, goal, o, tc ? &bvh : NULL, track_ids, tc,
                     scratch, why, sizeof(why)))
    return fail(out, why[0] ? ROUTER_ERR_UNVERIFIED : ROUTER_ERR_NO_PATH,
                why[0] ? why : "endpoint connector is blocked");
  G2Point *reverse = arena_alloc_array(arena, sizeof(*reverse), count);
  G2Point *path = arena_alloc_array(arena, sizeof(*path), count + 2);
  if (!reverse || !path)
    return fail(out, ROUTER_ERR_MEMORY, "route output allocation failed");
  size_t rn = 0, p = target;
  while (p != ROUTER_NO_NODE && rn < count) {
    reverse[rn++] = (G2Point){minx + (G2Nm)(p % nx) * o->grid_pitch_nm,
                              miny + (G2Nm)(p / nx) * o->grid_pitch_nm};
    if (p == source)
      break;
    p = parent[p];
  }
  if (rn == 0 ||
      (size_t)(reverse[rn - 1].x - minx) / (size_t)o->grid_pitch_nm != sx ||
      (size_t)(reverse[rn - 1].y - miny) / (size_t)o->grid_pitch_nm != sy)
    return fail(out, ROUTER_ERR_GEOMETRY, "A* parent chain is invalid");
  size_t pn = 0;
  path[pn++] = start;
  for (size_t i = rn; i > 0; --i) {
    G2Point v = reverse[i - 1];
    if (v.x != path[pn - 1].x || v.y != path[pn - 1].y)
      path[pn++] = v;
  }
  if (goal.x != path[pn - 1].x || goal.y != path[pn - 1].y)
    path[pn++] = goal;
  out->points = path;
  out->point_count = pn;
  out->cost = gcost[target];
  out->status = ROUTER_OK;
  (void)snprintf(out->message, sizeof(out->message),
                 "route found with deterministic 8-neighbour A*");
  return ROUTER_OK;
}

/* Native two-layer weighted wavefront (Dijkstra): no heuristic can prematurely
 * prune a legal layer transition. Multiple pad access cells avoid the old
 * single rounded endpoint failure. All costs and geometry are integer based. */
/* Use declared physical stackup, not an MCU-specific layer assumption.
 * Older in-memory two-layer callers may omit the layer table. */
static size_t wave_layers(const Board *b, BoardLayer *layers) {
  BoardLayerMask mask = 0;
  for (size_t i = 0; i < b->layer_count; ++i)
    if (board_layer_is_copper(b->layers[i].id))
      mask |= BOARD_LAYER_BIT(b->layers[i].id);
  if (!b->layer_count && b->rules.copper_layers == 2)
    mask =
        BOARD_LAYER_BIT(BOARD_LAYER_F_CU) | BOARD_LAYER_BIT(BOARD_LAYER_B_CU);
  if (!(mask & BOARD_LAYER_BIT(BOARD_LAYER_F_CU)) ||
      !(mask & BOARD_LAYER_BIT(BOARD_LAYER_B_CU)))
    return 0;
  size_t n = 0;
  for (unsigned l = 0; l <= (unsigned)BOARD_LAYER_B_CU; ++l)
    if (mask & BOARD_LAYER_BIT(l))
      layers[n++] = (BoardLayer)l;
  return n == b->rules.copper_layers ? n : 0;
}
static bool wave_via_clear(const Board *b, G2Point p, const RouterOptions *o,
                           const CopperRoutePlanOptions *plan, G2Aabb bounds,
                           const BoardLayer *layers, size_t layer_count) {
  G2Nm r = plan->via_size_nm / 2 + plan->via_size_nm % 2;
  G2Nm edge = r + o->edge_clearance_nm;
  if (p.x < bounds.min.x + edge || p.x > bounds.max.x - edge ||
      p.y < bounds.min.y + edge || p.y > bounds.max.y - edge)
    return false;
  RouterOptions v = *o;
  v.trace_width_nm = plan->via_size_nm;
  char why[160] = {0};
  for (size_t l = 0; l < layer_count; ++l) {
    v.layer = layers[l];
    if (!segment_clear(b, p, p, &v, NULL, NULL, 0, NULL, why, sizeof(why)))
      return false;
  }
  /* No via-in-pad, including same-net pads; no overlapping drilled vias. */
  for (size_t i = 0; i < b->pad_count; ++i) {
    G2Aabb box;
    G2Order order;
    if (board_pad_aabb(&b->pads[i], &box) != BOARD_OK ||
        g2_compare_segment_aabb_distance(p, p, box, r + o->clearance_nm,
                                         &order) != G2_OK ||
        order == G2_ORDER_LESS)
      return false;
  }
  for (size_t i = 0; i < b->via_count; ++i) {
    G2Circle c = {b->vias[i].pos, b->vias[i].size / 2 + b->vias[i].size % 2};
    G2Order order;
    if (g2_compare_segment_circle_distance(p, p, c, r + o->clearance_nm,
                                           &order) != G2_OK ||
        order == G2_ORDER_LESS)
      return false;
  }
  for (size_t i = 0; i < b->zone_count; ++i) {
    const BoardZone *z = &b->zones[i];
    if (!z->is_keepout || (!z->no_vias && !z->no_copper))
      continue;
    if (z->pt_count < 3 || z->first_pt > b->zone_pt_count ||
        z->pt_count > b->zone_pt_count - z->first_pt)
      return false;
    G2Polygon poly = {b->zone_pts + z->first_pt, z->pt_count};
    G2Order order;
    if (g2_compare_segment_polygon_distance(p, p, poly, r + o->clearance_nm,
                                            &order) != G2_OK ||
        order == G2_ORDER_LESS)
      return false;
  }
  return true;
}
static bool same_point(G2Point a, G2Point b) {
  return a.x == b.x && a.y == b.y;
}
static void wave_append(G2Point *points, BoardLayer *layers, size_t *n,
                        G2Point p, BoardLayer l) {
  if (*n && same_point(points[*n - 1], p) && layers[*n - 1] == l)
    return;
  if (*n >= 2 && layers[*n - 2] == l && layers[*n - 1] == l) {
    G2Point a = points[*n - 2], b = points[*n - 1];
    G2Nm dx = b.x - a.x, dy = b.y - a.y, ex = p.x - b.x, ey = p.y - b.y;
    /* Coordinates are bounded to +/-1e9 nm. Products fit signed 64-bit;
       use direction tests separately to avoid overflowing a dot product. */
    if (dx * ey == dy * ex && ((dx >= 0 && ex >= 0) || (dx <= 0 && ex <= 0)) &&
        ((dy >= 0 && ey >= 0) || (dy <= 0 && ey <= 0))) {
      points[*n - 1] = p;
      return;
    }
  }
  points[*n] = p;
  layers[*n] = l;
  ++*n;
}
static G2Point wave_point(size_t cell, size_t nx, G2Nm x, G2Nm y, G2Nm pitch) {
  return (G2Point){x + (G2Nm)(cell % nx) * pitch,
                   y + (G2Nm)(cell / nx) * pitch};
}
static RouterStatus route_wavefront_core(const Board *b, const BoardPad *start,
                                         const BoardPad *goal,
                                         const RouterOptions *base,
                                         const CopperRoutePlanOptions *plan,
                                         Arena *arena, RouterResult *out,
                                         bool local) {
  memset(out, 0, sizeof(*out));
  if (!route_congestion_map_valid(base->congestion_map))
    return fail(out, ROUTER_ERR_ARGUMENT, "invalid congestion map");
  if (b->arc_track_count || b->edge_count != 1 ||
      b->edges[0].kind != BOARD_EDGE_RECT)
    return fail(out, ROUTER_ERR_UNVERIFIED,
                "wavefront requires rectangular board and supported copper");
  for (size_t i = 0; i < b->pad_count; ++i)
    if (b->pads[i].shape == BOARD_PAD_CUSTOM)
      return fail(out, ROUTER_ERR_UNVERIFIED,
                  "custom pad routing geometry unsupported");
  G2Aabb bounds;
  if (board_bounds(b, &bounds) != BOARD_OK)
    return fail(out, ROUTER_ERR_GEOMETRY, "board bounds unavailable");
  G2Nm margin = 0, pitch = base->grid_pitch_nm;
  if (base->trace_width_nm > G2_COORD_MAX_NM ||
      base->clearance_nm > G2_COORD_MAX_NM ||
      base->edge_clearance_nm > G2_COORD_MAX_NM || pitch > G2_COORD_MAX_NM ||
      !ceil_half_positive(base->trace_width_nm, &margin) ||
      !add_checked(margin, base->edge_clearance_nm, &margin))
    return fail(out, ROUTER_ERR_RANGE, "invalid routing dimensions");
  G2Nm x = bounds.min.x + margin, y = bounds.min.y + margin;
  G2Nm xmax = bounds.max.x - margin, ymax = bounds.max.y - margin;
  if (x > xmax || y > ymax)
    return fail(out, ROUTER_ERR_RANGE, "no routable interior");
  BoardLayer ls[32];
  size_t layer_count = wave_layers(b, ls);
  if (layer_count < 2)
    return fail(out, ROUTER_ERR_ARGUMENT,
                "explicit supported copper stackup required");
  if (start->pos.x < x || start->pos.x > xmax || start->pos.y < y ||
      start->pos.y > ymax || goal->pos.x < x || goal->pos.x > xmax ||
      goal->pos.y < y || goal->pos.y > ymax)
    return fail(out, ROUTER_ERR_RANGE, "pad centre outside routable interior");
  RouterOptions o = *base;
  char why[160] = {0};
  /* Direct octilinear visibility path: no grid allocation on simple nets.
     Try both legal 45-degree elbows, then fall back to the wavefront. */
  G2Nm ddx = goal->pos.x - start->pos.x, ddy = goal->pos.y - start->pos.y;
  G2Nm ax = ddx < 0 ? -ddx : ddx, ay = ddy < 0 ? -ddy : ddy,
       m = ax < ay ? ax : ay;
  G2Point bends[2] = {
      {start->pos.x + (ddx < 0 ? -m : m), start->pos.y + (ddy < 0 ? -m : m)},
      {goal->pos.x - (ddx < 0 ? -m : m), goal->pos.y - (ddy < 0 ? -m : m)}};
  if ((ax || ay) &&
      !(base->congestion_map && base->congestion_map->has_history))
    for (size_t l = 0; l < layer_count; ++l) {
      o.layer = ls[l];
      if (!layer_mask_has(start->layers, o.layer) ||
          !layer_mask_has(goal->layers, o.layer))
        continue;
      for (size_t k = 0; k < 2; ++k) {
        G2Point q = bends[k];
        if (!segment_clear(b, start->pos, q, &o, NULL, NULL, 0, NULL, why,
                           sizeof(why)) ||
            !segment_clear(b, q, goal->pos, &o, NULL, NULL, 0, NULL, why,
                           sizeof(why)))
          continue;
        G2Point *points = arena_alloc_array(arena, sizeof(*points), 3);
        BoardLayer *layers = arena_alloc_array(arena, sizeof(*layers), 3);
        size_t n = 0;
        if (!points || !layers)
          return fail(out, ROUTER_ERR_MEMORY, "direct path allocation");
        wave_append(points, layers, &n, start->pos, o.layer);
        wave_append(points, layers, &n, q, o.layer);
        wave_append(points, layers, &n, goal->pos, o.layer);
        out->points = points;
        out->point_layers = layers;
        out->point_count = n;
        out->cost = (uint64_t)((ax + ay) * 10 / pitch);
        return fail(out, ROUTER_OK, "exact octilinear visibility path");
      }
    }
  if (local) {
    /* A corridor is only an acceleration. On failure the wrapper retries
       the full board; no global path is discarded on corridor failure. */
    G2Nm padding = 4000000;
    if (pitch > padding / 4)
      padding = 4 * pitch;
    G2Nm minx = start->pos.x < goal->pos.x ? start->pos.x : goal->pos.x,
         maxx = start->pos.x > goal->pos.x ? start->pos.x : goal->pos.x;
    G2Nm miny = start->pos.y < goal->pos.y ? start->pos.y : goal->pos.y,
         maxy = start->pos.y > goal->pos.y ? start->pos.y : goal->pos.y;
    if (minx - padding > x)
      x += ((minx - padding - x) / pitch) * pitch;
    if (miny - padding > y)
      y += ((miny - padding - y) / pitch) * pitch;
    if (maxx + padding < xmax)
      xmax = maxx + padding;
    if (maxy + padding < ymax)
      ymax = maxy + padding;
  }
  uint64_t nx64 = (uint64_t)((xmax - x) / pitch) + 1,
           ny64 = (uint64_t)((ymax - y) / pitch) + 1;
  if (nx64 > SIZE_MAX || ny64 > SIZE_MAX || nx64 > SIZE_MAX / ny64 ||
      nx64 * ny64 > base->max_cells / layer_count)
    return fail(out, ROUTER_ERR_LIMIT, "multilayer grid exceeds state budget");
  size_t nx = (size_t)nx64, cells = nx * (size_t)ny64,
         count = layer_count * cells;
  uint64_t *cost = arena_alloc_array(arena, sizeof(*cost), count);
  size_t *parent = arena_alloc_array(arena, sizeof(*parent), count),
         *hn = arena_alloc_array(arena, sizeof(*hn), count),
         *hp = arena_alloc_array(arena, sizeof(*hp), count);
  uint8_t *closed = arena_alloc_array(arena, sizeof(*closed), count),
          *targets = arena_alloc_array(arena, sizeof(*targets), count),
          *via_cache = arena_alloc_array(arena, 1, cells);
  if (!cost || !parent || !hn || !hp || !closed || !targets || !via_cache)
    return fail(out, ROUTER_ERR_MEMORY, "wavefront workspace");
  memset(via_cache, 0, cells);
  for (size_t i = 0; i < count; ++i) {
    cost[i] = ROUTER_INF;
    parent[i] = ROUTER_NO_NODE;
    hp[i] = ROUTER_NO_NODE;
    closed[i] = 0;
    targets[i] = 0;
  }
  MinHeap heap = {hn, hp, 0, cost, NULL};
  /* Seed/access candidates within one grid step of each rounded location.
     Connector geometry is checked before entering the search. */
  for (size_t k = 0; k < 2; ++k) {
    const BoardPad *pad = k ? goal : start;
    G2Nm ix = (pad->pos.x - x + pitch / 2) / pitch,
         iy = (pad->pos.y - y + pitch / 2) / pitch;
    for (size_t l = 0; l < layer_count; ++l) {
      if (!layer_mask_has(pad->layers, ls[l]))
        continue;
      o.layer = ls[l];
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          G2Nm cx = ix + dx, cy = iy + dy;
          if (cx < 0 || cy < 0 || (uint64_t)cx >= nx64 || (uint64_t)cy >= ny64)
            continue;
          size_t c = (size_t)cy * nx + (size_t)cx, id = l * cells + c;
          G2Point p = wave_point(c, nx, x, y, pitch);
          if (!segment_clear(b, pad->pos, p, &o, NULL, NULL, 0, NULL, why,
                             sizeof(why)))
            continue;
          if (k)
            targets[id] = 1;
          else {
            G2Nm ox = p.x - pad->pos.x, oy = p.y - pad->pos.y;
            if (ox < 0)
              ox = -ox;
            if (oy < 0)
              oy = -oy;
            cost[id] = sat_add(
                (uint64_t)((ox + oy) * 10 / pitch),
                route_congestion_cost(base->congestion_map, p, ls[l],
                                      base->congestion_penalty));
            heap_insert_or_decrease(&heap, id);
          }
        }
    }
  }
  size_t end = ROUTER_NO_NODE;
  static const int8_t dx[8] = {1, 0, -1, 0, 1, -1, -1, 1},
                      dy[8] = {0, 1, 0, -1, 1, 1, -1, -1};
  while (heap.count) {
    if (base->max_expanded_nodes &&
        out->expanded_nodes >= base->max_expanded_nodes)
      return fail(out, ROUTER_ERR_LIMIT,
                  "wavefront expansion budget exhausted");
    size_t cur = heap_pop(&heap), l = cur / cells, c = cur % cells;
    if (closed[cur])
      continue;
    closed[cur] = 1;
    ++out->expanded_nodes;
    if (targets[cur]) {
      end = cur;
      break;
    }
    o.layer = ls[l];
    G2Point p = wave_point(c, nx, x, y, pitch);
    for (size_t d = 0; d < 8 + layer_count; ++d) {
      size_t q;
      uint64_t step;
      if (d >= 8) {
        size_t other = d - 8;
        if (other == l)
          continue;
        q = other * cells + c;
        step = plan->via_cost ? plan->via_cost : 80;
        if (closed[q])
          continue;
        if (!via_cache[c])
          via_cache[c] =
              wave_via_clear(b, p, &o, plan, bounds, ls, layer_count) ? 2 : 1;
        if (via_cache[c] != 2)
          continue;
      } else {
        G2Nm cx = (G2Nm)(c % nx) + dx[d], cy = (G2Nm)(c / nx) + dy[d];
        if (cx < 0 || cy < 0 || (uint64_t)cx >= nx64 || (uint64_t)cy >= ny64)
          continue;
        size_t qc = (size_t)cy * nx + (size_t)cx;
        q = l * cells + qc;
        step = d < 4 ? 10 : 14;
        if (closed[q] ||
            !segment_clear(b, p, wave_point(qc, nx, x, y, pitch), &o, NULL,
                           NULL, 0, NULL, why, sizeof(why)))
          continue;
      }
      BoardLayer next_layer = ls[q / cells];
      G2Point next_point = wave_point(q % cells, nx, x, y, pitch);
      step = sat_add(
          step, route_congestion_cost(base->congestion_map, next_point,
                                      next_layer, base->congestion_penalty));
      uint64_t next = sat_add(cost[cur], step);
      if (next < cost[q]) {
        cost[q] = next;
        parent[q] = cur;
        heap_insert_or_decrease(&heap, q);
      }
    }
  }
  if (end == ROUTER_NO_NODE)
    return fail(out, ROUTER_ERR_NO_PATH, "no legal multilayer wavefront path");
  size_t *reverse = arena_alloc_array(arena, sizeof(*reverse), count);
  G2Point *points = arena_alloc_array(arena, sizeof(*points), count + 2);
  BoardLayer *layers = arena_alloc_array(arena, sizeof(*layers), count + 2);
  if (!reverse || !points || !layers)
    return fail(out, ROUTER_ERR_MEMORY, "wavefront result allocation");
  size_t rn = 0, n = 0;
  for (size_t p = end; p != ROUTER_NO_NODE; p = parent[p]) {
    if (rn >= count)
      return fail(out, ROUTER_ERR_GEOMETRY, "wavefront parent cycle");
    reverse[rn++] = p;
  }
  wave_append(points, layers, &n, start->pos, ls[reverse[rn - 1] / cells]);
  for (size_t i = rn; i > 0; --i) {
    size_t id = reverse[i - 1];
    wave_append(points, layers, &n, wave_point(id % cells, nx, x, y, pitch),
                ls[id / cells]);
  }
  wave_append(points, layers, &n, goal->pos, ls[end / cells]);
  if (n < 2)
    return fail(out, ROUTER_ERR_GEOMETRY, "coincident terminal centres");
  /* Reject self-overlapping plated holes before any path is committed. */
  for (size_t i = 1; i < n; ++i)
    if (layers[i] != layers[i - 1]) {
      for (size_t j = 1; j < i; ++j)
        if (layers[j] != layers[j - 1]) {
          G2Circle c = {points[j],
                        plan->via_size_nm / 2 + plan->via_size_nm % 2};
          G2Order order;
          if (g2_compare_segment_circle_distance(points[i], points[i], c,
                                                 plan->via_size_nm / 2 +
                                                     plan->via_size_nm % 2 +
                                                     base->clearance_nm,
                                                 &order) != G2_OK ||
              order == G2_ORDER_LESS)
            return fail(out, ROUTER_ERR_NO_PATH,
                        "wavefront proposed overlapping vias; try a higher via "
                        "cost or wider access grid");
        }
    }
  out->points = points;
  out->point_layers = layers;
  out->point_count = n;
  out->cost = cost[end];
  return fail(out, ROUTER_OK, "weighted multilayer wavefront path");
}

static RouterStatus route_wavefront(const Board *b, const BoardPad *start,
                                    const BoardPad *goal,
                                    const RouterOptions *base,
                                    const CopperRoutePlanOptions *plan,
                                    Arena *arena, RouterResult *out) {
  Arena local;
  arena_init(&local, 65536);
  RouterOptions limited = *base;
  /* Reserve most of the expansion budget for the global fallback. */
  if (limited.max_expanded_nodes > 8)
    limited.max_expanded_nodes /= 4;
  RouterResult r;
  RouterStatus status =
      route_wavefront_core(b, start, goal, &limited, plan, &local, &r, true);
  size_t spent = r.expanded_nodes;
  if (status == ROUTER_OK) {
    *out = r;
    out->points = arena_alloc_array(arena, sizeof(*out->points), r.point_count);
    out->point_layers =
        arena_alloc_array(arena, sizeof(*out->point_layers), r.point_count);
    if (!out->points || !out->point_layers) {
      arena_destroy(&local);
      return fail(out, ROUTER_ERR_MEMORY, "path copy failed");
    }
    memcpy(out->points, r.points, r.point_count * sizeof(*out->points));
    memcpy(out->point_layers, r.point_layers,
           r.point_count * sizeof(*out->point_layers));
    arena_destroy(&local);
    return status;
  }
  arena_destroy(&local);
  if (status != ROUTER_ERR_NO_PATH && status != ROUTER_ERR_LIMIT) {
    *out = r;
    out->points = NULL;
    out->point_layers = NULL;
    out->point_count = 0;
    return status;
  }
  RouterOptions full = *base;
  if (full.max_expanded_nodes) {
    if (spent >= full.max_expanded_nodes) {
      *out = r;
      out->points = NULL;
      out->point_layers = NULL;
      out->point_count = 0;
      return ROUTER_ERR_LIMIT;
    }
    full.max_expanded_nodes -= spent;
  }
  status = route_wavefront_core(b, start, goal, &full, plan, arena, out, false);
  out->expanded_nodes = spent > SIZE_MAX - out->expanded_nodes
                            ? SIZE_MAX
                            : spent + out->expanded_nodes;
  return status;
}

static int route_connection_order(const CopperRouteConnection *connections,
                                  size_t a, size_t b) {
  if (connections[a].priority != connections[b].priority)
    return connections[a].priority > connections[b].priority ? -1 : 1;
  if (connections[a].net_id == connections[b].net_id)
    return 0;
  return connections[a].net_id < connections[b].net_id ? -1 : 1;
}

static void route_sort_u32(uint32_t *values, size_t count) {
  for (size_t i = 1u; i < count; ++i) {
    uint32_t value = values[i];
    size_t j = i;
    while (j > 0u && values[j - 1u] > value) {
      values[j] = values[j - 1u];
      --j;
    }
    values[j] = value;
  }
}

static void route_sat_inc(size_t *value) {
  if (value && *value < SIZE_MAX)
    ++*value;
}

static void route_set_branch_status(RouterResult *route, RouterStatus status,
                                    const char *message) {
  if (!route)
    return;
  memset(route, 0, sizeof(*route));
  route->status = status;
  (void)snprintf(route->message, sizeof(route->message), "%s",
                 message ? message : "");
}

/* Manhattan distance is used only to order candidate tree edges; A* remains
 * responsible for finding collision-free paths. Unsigned subtraction keeps
 * the absolute difference defined for the validated signed coordinates. */
static uint64_t route_pad_distance(const BoardPad *a, const BoardPad *b) {
  uint64_t dx = a->pos.x >= b->pos.x ? (uint64_t)a->pos.x - (uint64_t)b->pos.x
                                     : (uint64_t)b->pos.x - (uint64_t)a->pos.x;
  uint64_t dy = a->pos.y >= b->pos.y ? (uint64_t)a->pos.y - (uint64_t)b->pos.y
                                     : (uint64_t)b->pos.y - (uint64_t)a->pos.y;
  return dx > UINT64_MAX - dy ? UINT64_MAX : dx + dy;
}

RouterStatus copper_route_plan(const Board *board,
                               const CopperRouteConnection *connections,
                               size_t connection_count,
                               const CopperRoutePlanOptions *options,
                               Arena *arena, CopperRoutePlanResult *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (!board || !options || !arena || !out ||
      (connection_count != 0u && !connections) ||
      (board->net_count != 0u && !board->nets) ||
      (board->pad_count != 0u && !board->pads) ||
      (board->track_count != 0u && !board->tracks) ||
      (board->via_count != 0u && !board->vias) ||
      (board->arc_track_count != 0u && !board->arc_tracks) ||
      (board->zone_count != 0u && !board->zones) ||
      (board->edge_count != 0u && !board->edges) ||
      (board->zone_pt_count != 0u && !board->zone_pts) ||
      (board->edge_pt_count != 0u && !board->edge_pts) ||
      !board_layer_is_copper(options->layer) || options->grid_pitch_nm <= 0 ||
      options->edge_clearance_nm < 0 || options->max_cells_per_route == 0u ||
      options->max_total_route_segments == 0u ||
      !route_congestion_map_valid(options->congestion_map) ||
      (options->two_layer &&
       (board->rules.copper_layers < 2u || board->rules.copper_layers > 32u ||
        options->via_drill_nm <= 0 ||
        options->via_size_nm <= options->via_drill_nm ||
        options->via_size_nm > G2_COORD_MAX_NM)))
    return ROUTER_ERR_ARGUMENT;
  BoardLayerMask route_mask = BOARD_LAYER_BIT(options->layer);
  if (options->two_layer) {
    BoardLayer layers[32];
    size_t n = wave_layers(board, layers);
    if (n < 2)
      return ROUTER_ERR_ARGUMENT;
    route_mask = 0;
    for (size_t l = 0; l < n; ++l)
      route_mask |= BOARD_LAYER_BIT(layers[l]);
  }
  if (connection_count == 0u) {
    out->complete = true;
    return ROUTER_OK;
  }
  if (connection_count > SIZE_MAX / sizeof(size_t) ||
      connection_count > SIZE_MAX / sizeof(uint32_t *) ||
      connection_count > SIZE_MAX / sizeof(size_t))
    return ROUTER_ERR_LIMIT;

  size_t *order =
      (size_t *)arena_alloc_array(arena, sizeof(*order), connection_count);
  uint32_t **terminals = (uint32_t **)arena_alloc_array(
      arena, sizeof(*terminals), connection_count);
  size_t *terminal_counts = (size_t *)arena_alloc_array(
      arena, sizeof(*terminal_counts), connection_count);
  if (!order || !terminals || !terminal_counts)
    return ROUTER_ERR_MEMORY;
  memset(terminals, 0, sizeof(*terminals) * connection_count);
  memset(terminal_counts, 0, sizeof(*terminal_counts) * connection_count);

  size_t branch_capacity = 0u;
  for (size_t i = 0u; i < connection_count; ++i) {
    const CopperRouteConnection *connection = &connections[i];
    if (connection->net_id == 0u ||
        !board_net_by_id(board, connection->net_id) ||
        !connection->terminal_pad_indices || connection->terminal_count == 0u ||
        connection->trace_width_nm <= 0 || connection->clearance_nm < 0 ||
        connection->terminal_count > SIZE_MAX / sizeof(uint32_t))
      return ROUTER_ERR_ARGUMENT;
    for (size_t j = 0u; j < i; ++j)
      if (connections[j].net_id == connection->net_id)
        return ROUTER_ERR_ARGUMENT;
    uint32_t *copy = (uint32_t *)arena_alloc_array(arena, sizeof(*copy),
                                                   connection->terminal_count);
    if (!copy)
      return ROUTER_ERR_MEMORY;
    memcpy(copy, connection->terminal_pad_indices,
           sizeof(*copy) * connection->terminal_count);
    for (size_t j = 0u; j < connection->terminal_count; ++j) {
      uint32_t pad_index = copy[j];
      if (pad_index >= board->pad_count ||
          board->pads[pad_index].net != connection->net_id ||
          (board->pads[pad_index].layers & route_mask) == 0u)
        return ROUTER_ERR_ARGUMENT;
    }
    route_sort_u32(copy, connection->terminal_count);
    size_t unique_count = 0u;
    for (size_t j = 0u; j < connection->terminal_count; ++j) {
      if (unique_count == 0u || copy[j] != copy[unique_count - 1u])
        copy[unique_count++] = copy[j];
    }
    terminals[i] = copy;
    terminal_counts[i] = unique_count;
    if (unique_count > 1u) {
      if (unique_count - 1u > SIZE_MAX - branch_capacity)
        return ROUTER_ERR_LIMIT;
      branch_capacity += unique_count - 1u;
    }
    order[i] = i;
  }
  for (size_t i = 1u; i < connection_count; ++i) {
    size_t value = order[i];
    size_t j = i;
    while (j > 0u &&
           route_connection_order(connections, value, order[j - 1u]) < 0) {
      order[j] = order[j - 1u];
      --j;
    }
    order[j] = value;
  }
  if (branch_capacity > SIZE_MAX / sizeof(*out->branches) ||
      connection_count > SIZE_MAX / sizeof(*out->nets))
    return ROUTER_ERR_LIMIT;
  out->nets = (CopperRouteNetResult *)arena_alloc_array(
      arena, sizeof(*out->nets), connection_count);
  out->branches = branch_capacity
                      ? (CopperRouteBranchResult *)arena_alloc_array(
                            arena, sizeof(*out->branches), branch_capacity)
                      : NULL;
  if (!out->nets || (branch_capacity != 0u && !out->branches))
    return ROUTER_ERR_MEMORY;
  out->net_count = connection_count;

  if (board->track_count > SIZE_MAX - options->max_total_route_segments)
    return ROUTER_ERR_LIMIT;
  size_t track_capacity =
      board->track_count + options->max_total_route_segments;
  if (track_capacity > SIZE_MAX / sizeof(BoardTrack))
    return ROUTER_ERR_LIMIT;
  BoardTrack *track_storage = (BoardTrack *)arena_alloc_array(
      arena, sizeof(*track_storage), track_capacity ? track_capacity : 1u);
  if (!track_storage)
    return ROUTER_ERR_MEMORY;
  if (board->track_count != 0u)
    memcpy(track_storage, board->tracks,
           sizeof(*track_storage) * board->track_count);
  size_t staged_track_count = board->track_count;
  Board staged = *board;
  staged.tracks = track_storage;
  staged.track_count = staged_track_count;

  size_t via_capacity = board->via_count, staged_via_count = board->via_count;
  BoardVia *via_storage = NULL;
  if (options->two_layer) {
    if (board->via_count > SIZE_MAX - options->max_total_route_segments)
      return ROUTER_ERR_LIMIT;
    via_capacity += options->max_total_route_segments;
    via_storage = arena_alloc_array(arena, sizeof(*via_storage), via_capacity);
    if (!via_storage)
      return ROUTER_ERR_MEMORY;
    if (board->via_count)
      memcpy(via_storage, board->vias, board->via_count * sizeof(*via_storage));
    staged.vias = via_storage;
  }
  RouterStatus first_failure = ROUTER_OK;
  bool stop = false;
  for (size_t oi = 0u; oi < connection_count; ++oi) {
    size_t ci = order[oi];
    const CopperRouteConnection *connection = &connections[ci];
    CopperRouteNetResult *net_result = &out->nets[oi];
    memset(net_result, 0, sizeof(*net_result));
    net_result->net_id = connection->net_id;
    net_result->source_connection_index = ci;
    net_result->status = ROUTER_OK;
    net_result->first_branch = out->branch_count;
    net_result->terminal_count = terminal_counts[ci];

    size_t terminal_count = terminal_counts[ci];
    if (terminal_count <= 1u)
      continue;

    if (stop) {
      net_result->status = ROUTER_ERR_SKIPPED;
      net_result->routed_terminal_count = 1u;
      for (size_t ti = 1u; ti < terminal_count; ++ti) {
        CopperRouteBranchResult *branch = &out->branches[out->branch_count++];
        memset(branch, 0, sizeof(*branch));
        branch->net_id = connection->net_id;
        branch->source_pad_index = terminals[ci][0];
        branch->target_pad_index = terminals[ci][ti];
        route_set_branch_status(&branch->route, ROUTER_ERR_SKIPPED,
                                "skipped after an earlier route failure");
        ++net_result->branch_count;
      }
      route_sat_inc(&out->failed_net_count);
      continue;
    }

    /* A multi-terminal net is grown as a tree. Start with the shortest
     * Manhattan pad pair, then repeatedly connect the nearest unconnected
     * terminal to any terminal already in the routed tree. Failed pairs are
     * remembered so alternate tree edges can be attempted without rip-up. */
    Arena net_arena;
    arena_init(&net_arena, 4096u);
    bool *connected = (bool *)arena_alloc_array(&net_arena, sizeof(*connected),
                                                terminal_count);
    if (!connected || terminal_count > SIZE_MAX / terminal_count) {
      arena_destroy(&net_arena);
      return ROUTER_ERR_MEMORY;
    }
    size_t pair_slots = terminal_count * terminal_count;
    uint8_t *tried_pairs = (uint8_t *)arena_alloc_array(
        &net_arena, sizeof(*tried_pairs), pair_slots);
    if (!tried_pairs) {
      arena_destroy(&net_arena);
      return ROUTER_ERR_MEMORY;
    }
    memset(connected, 0, sizeof(*connected) * terminal_count);
    memset(tried_pairs, 0, sizeof(*tried_pairs) * pair_slots);

    size_t connected_count = 0u;
    RouterStatus net_failure = ROUTER_ERR_NO_PATH;
    uint32_t failed_source_pad = terminals[ci][0];
    uint32_t failed_target_pad = terminals[ci][1];
    RouterResult last_failure;
    route_set_branch_status(&last_failure, ROUTER_ERR_NO_PATH,
                            "no candidate tree edge could be routed");

    while (connected_count < terminal_count) {
      size_t best_source = SIZE_MAX;
      size_t best_target = SIZE_MAX;
      uint64_t best_distance = UINT64_MAX;

      if (connected_count == 0u) {
        /* Select the shortest first pair; deterministic pad-index tie-break. */
        for (size_t a = 0u; a < terminal_count; ++a) {
          for (size_t b = a + 1u; b < terminal_count; ++b) {
            if (tried_pairs[a * terminal_count + b])
              continue;
            uint64_t distance = route_pad_distance(
                &board->pads[terminals[ci][a]], &board->pads[terminals[ci][b]]);
            if (best_source == SIZE_MAX || distance < best_distance ||
                (distance == best_distance &&
                 (terminals[ci][a] < terminals[ci][best_source] ||
                  (terminals[ci][a] == terminals[ci][best_source] &&
                   terminals[ci][b] < terminals[ci][best_target])))) {
              best_source = a;
              best_target = b;
              best_distance = distance;
            }
          }
        }
      } else {
        /* Prim-style expansion: connect the closest tree pad to an
         * unconnected pad. Retry other pairs when a candidate is blocked. */
        for (size_t a = 0u; a < terminal_count; ++a) {
          if (!connected[a])
            continue;
          for (size_t b = 0u; b < terminal_count; ++b) {
            if (connected[b] || tried_pairs[a * terminal_count + b])
              continue;
            uint64_t distance = route_pad_distance(
                &board->pads[terminals[ci][a]], &board->pads[terminals[ci][b]]);
            if (best_source == SIZE_MAX || distance < best_distance ||
                (distance == best_distance &&
                 (terminals[ci][a] < terminals[ci][best_source] ||
                  (terminals[ci][a] == terminals[ci][best_source] &&
                   terminals[ci][b] < terminals[ci][best_target])))) {
              best_source = a;
              best_target = b;
              best_distance = distance;
            }
          }
        }
      }

      if (best_source == SIZE_MAX || best_target == SIZE_MAX)
        break;

      uint32_t source_pad_index = terminals[ci][best_source];
      uint32_t target_pad_index = terminals[ci][best_target];
      tried_pairs[best_source * terminal_count + best_target] = 1u;
      tried_pairs[best_target * terminal_count + best_source] = 1u;

      size_t remaining_budget = 0u;
      if (options->max_total_expanded_nodes != 0u) {
        if (out->expanded_nodes_total >= options->max_total_expanded_nodes) {
          net_failure = ROUTER_ERR_LIMIT;
          route_set_branch_status(&last_failure, ROUTER_ERR_LIMIT,
                                  "global route expansion budget exhausted");
          failed_source_pad = source_pad_index;
          failed_target_pad = target_pad_index;
          break;
        }
        remaining_budget =
            options->max_total_expanded_nodes - out->expanded_nodes_total;
      }

      RouterOptions route_options;
      memset(&route_options, 0, sizeof(route_options));
      route_options.layer = options->layer;
      route_options.net = connection->net_id;
      route_options.grid_pitch_nm = options->grid_pitch_nm;
      route_options.trace_width_nm = connection->trace_width_nm;
      route_options.clearance_nm = connection->clearance_nm;
      route_options.edge_clearance_nm = options->edge_clearance_nm;
      route_options.max_cells = options->max_cells_per_route;
      route_options.max_expanded_nodes = remaining_budget;
      route_options.congestion_map = options->congestion_map;
      route_options.congestion_penalty = options->congestion_penalty;

      Arena attempt_arena;
      arena_init(&attempt_arena, 65536u);
      RouterResult route;
      RouterStatus route_status =
          options->two_layer
              ? route_wavefront(&staged, &board->pads[source_pad_index],
                                &board->pads[target_pad_index], &route_options,
                                options, &attempt_arena, &route)
              : copper_route_astar(&staged, board->pads[source_pad_index].pos,
                                   board->pads[target_pad_index].pos,
                                   &route_options, &attempt_arena, &route);
      if (route.expanded_nodes <= SIZE_MAX - out->expanded_nodes_total)
        out->expanded_nodes_total += route.expanded_nodes;
      else
        out->expanded_nodes_total = SIZE_MAX;

      if (route_status == ROUTER_OK) {
        G2Point *saved_points =
            arena_alloc_array(arena, sizeof(*saved_points), route.point_count);
        BoardLayer *saved_layers =
            route.point_layers ? arena_alloc_array(arena, sizeof(*saved_layers),
                                                   route.point_count)
                               : NULL;
        if (!saved_points || (route.point_layers && !saved_layers)) {
          arena_destroy(&attempt_arena);
          net_failure = ROUTER_ERR_MEMORY;
          route_set_branch_status(&last_failure, ROUTER_ERR_MEMORY,
                                  "routed branch point copy allocation failed");
          failed_source_pad = source_pad_index;
          failed_target_pad = target_pad_index;
          break;
        }
        RouterStatus append_status = route_plan_append_path(
            &staged, track_storage, track_capacity, &staged_track_count,
            via_storage, via_capacity, &staged_via_count, &route,
            connection->net_id, options->layer, connection->trace_width_nm,
            options->via_size_nm, options->via_drill_nm);
        if (append_status != ROUTER_OK) {
          arena_destroy(&attempt_arena);
          net_failure = append_status;
          route_set_branch_status(
              &last_failure, append_status,
              "routed branch could not be appended to the staged board");
          failed_source_pad = source_pad_index;
          failed_target_pad = target_pad_index;
          break;
        }
        memcpy(saved_points, route.points,
               sizeof(*saved_points) * route.point_count);
        CopperRouteBranchResult *branch = &out->branches[out->branch_count++];
        memset(branch, 0, sizeof(*branch));
        branch->net_id = connection->net_id;
        branch->source_pad_index = source_pad_index;
        branch->target_pad_index = target_pad_index;
        branch->route = route;
        branch->route.points = saved_points;
        if (saved_layers)
          memcpy(saved_layers, route.point_layers,
                 route.point_count * sizeof(*saved_layers));
        branch->route.point_layers = saved_layers;
        ++net_result->branch_count;
        staged.track_count = staged_track_count;
        out->generated_track_count = staged_track_count - board->track_count;
        if (!connected[best_source]) {
          connected[best_source] = true;
          ++connected_count;
        }
        if (!connected[best_target]) {
          connected[best_target] = true;
          ++connected_count;
        }
        net_result->routed_terminal_count = connected_count;
        arena_destroy(&attempt_arena);
        continue;
      }

      last_failure = route;
      last_failure.points = NULL;
      last_failure.point_layers = NULL;
      last_failure.point_count = 0;
      net_failure = route_status;
      failed_source_pad = source_pad_index;
      failed_target_pad = target_pad_index;
      arena_destroy(&attempt_arena);
      if (route_status != ROUTER_ERR_NO_PATH &&
          route_status != ROUTER_ERR_UNVERIFIED)
        break;
    }

    if (connected_count != terminal_count) {
      /* Keep one representative failed edge in addition to successful tree
       * edges; branch capacity remains bounded by terminal_count - 1. */
      if (out->branch_count < branch_capacity) {
        CopperRouteBranchResult *branch = &out->branches[out->branch_count++];
        memset(branch, 0, sizeof(*branch));
        branch->net_id = connection->net_id;
        branch->source_pad_index = failed_source_pad;
        branch->target_pad_index = failed_target_pad;
        branch->route = last_failure;
        ++net_result->branch_count;
      }
      net_result->status = net_failure;
      if (first_failure == ROUTER_OK)
        first_failure = net_failure;
      route_sat_inc(&out->failed_net_count);
      if (!options->continue_after_failure)
        stop = true;
    } else {
      net_result->status = ROUTER_OK;
      net_result->routed_terminal_count = connected_count;
    }
    arena_destroy(&net_arena);
  }
  out->generated_tracks = track_storage + board->track_count;
  out->generated_track_count = staged_track_count - board->track_count;
  out->generated_vias = via_storage ? via_storage + board->via_count : NULL;
  out->generated_via_count = staged_via_count - board->via_count;
  out->complete = first_failure == ROUTER_OK && out->failed_net_count == 0u;
  return out->complete ? ROUTER_OK : first_failure;
}
