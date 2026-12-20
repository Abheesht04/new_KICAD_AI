#include "route_search.h"
#include "connectivity.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t net, pad; } NetPad;
static int netpad_cmp(const void *aa,const void *bb) {
  const NetPad *a=aa,*b=bb;
  if(a->net!=b->net)return a->net<b->net?-1:1;
  return a->pad==b->pad?0:a->pad<b->pad?-1:1;
}
RouterStatus copper_route_connections_from_board(const Board *b,G2Nm width,G2Nm gap,
  Arena *a,CopperRouteConnection **out,size_t *n) {
  if(!b||!a||!out||!n||width<=0||gap<0||b->pad_count>UINT32_MAX||
     (b->pad_count&&!b->pads))return ROUTER_ERR_ARGUMENT;
  *out=NULL;*n=0;
  if(!b->pad_count)return ROUTER_OK;
  NetPad *p=arena_alloc_array(a,sizeof(*p),b->pad_count);
  uint32_t *indices=arena_alloc_array(a,sizeof(*indices),b->pad_count);
  CopperRouteConnection *c=arena_alloc_array(a,sizeof(*c),b->pad_count/2+1);
  if(!p||!indices||!c)return ROUTER_ERR_MEMORY;
  size_t count=0;
  for(size_t i=0;i<b->pad_count;++i)if(b->pads[i].net){
    if(!board_net_by_id(b,b->pads[i].net))return ROUTER_ERR_ARGUMENT;
    p[count++]=(NetPad){b->pads[i].net,(uint32_t)i};
  }
  qsort(p,count,sizeof(*p),netpad_cmp);
  for(size_t i=0;i<count;++i)indices[i]=p[i].pad;
  for(size_t i=0;i<count;){size_t j=i+1;while(j<count&&p[j].net==p[i].net)++j;
    if(j-i>=2){size_t k=(*n)++;c[k]=(CopperRouteConnection){p[i].net,indices+i,j-i,0,width,gap};}
    i=j;
  }
  *out=c;return ROUTER_OK;
}
static bool copy_board(const Board *b,const CopperRoutePlanResult *p,Arena *a,Board *out){
  *out=*b;
  if(p->generated_track_count){
    if(b->track_count>SIZE_MAX-p->generated_track_count)return false;
    out->track_count=b->track_count+p->generated_track_count;
    out->tracks=arena_alloc_array(a,sizeof(*out->tracks),out->track_count);
    if(!out->tracks)return false;
    if(b->track_count)memcpy(out->tracks,b->tracks,b->track_count*sizeof(*out->tracks));
    memcpy(out->tracks+b->track_count,p->generated_tracks,p->generated_track_count*sizeof(*out->tracks));
  }
  if(p->generated_via_count){
    if(b->via_count>SIZE_MAX-p->generated_via_count)return false;
    out->via_count=b->via_count+p->generated_via_count;
    out->vias=arena_alloc_array(a,sizeof(*out->vias),out->via_count);
    if(!out->vias)return false;
    if(b->via_count)memcpy(out->vias,b->vias,b->via_count*sizeof(*out->vias));
    memcpy(out->vias+b->via_count,p->generated_vias,p->generated_via_count*sizeof(*out->vias));
  }
  return true;
}
static bool save_plan(const Board *b,const CopperRoutePlanResult *p,Arena *a,CopperRouteSearchResult *r){
  CopperRoutePlanResult q=*p;
  if(!copy_board(b,p,a,&r->board))return false;
  q.generated_tracks=p->generated_track_count?r->board.tracks+b->track_count:NULL;
  q.generated_vias=p->generated_via_count?r->board.vias+b->via_count:NULL;
  q.nets=p->net_count?arena_alloc_array(a,sizeof(*q.nets),p->net_count):NULL;
  q.branches=p->branch_count?arena_alloc_array(a,sizeof(*q.branches),p->branch_count):NULL;
  if((p->net_count&&!q.nets)||(p->branch_count&&!q.branches))return false;
  if(p->net_count)memcpy(q.nets,p->nets,p->net_count*sizeof(*q.nets));
  if(p->branch_count)memcpy(q.branches,p->branches,p->branch_count*sizeof(*q.branches));
  for(size_t i=0;i<q.branch_count;++i){RouterResult *x=&q.branches[i].route;
    const RouterResult *s=&p->branches[i].route;
    x->points=NULL;x->point_layers=NULL;
    if(s->status!=ROUTER_OK){x->point_count=0;continue;}
    if(s->point_count){x->points=arena_alloc_array(a,sizeof(*x->points),s->point_count);
      if(!x->points)return false;
      memcpy(x->points,s->points,s->point_count*sizeof(*x->points));
      if(s->point_layers){x->point_layers=arena_alloc_array(a,sizeof(*x->point_layers),s->point_count);
        if(!x->point_layers)return false;
        memcpy(x->point_layers,s->point_layers,s->point_count*sizeof(*x->point_layers));}}
  }
  r->plan=q;return true;
}
static bool better(const CopperRouteTrial *a,const CopperRouteTrial *b){
  if(a->complete!=b->complete)return a->complete;
  if(a->unresolved!=b->unresolved)return a->unresolved<b->unresolved;
  if(a->score.unverified!=b->score.unverified)return a->score.unverified<b->score.unverified;
  if(a->score.loss_w!=b->score.loss_w)return a->score.loss_w<b->score.loss_w;
  if(a->score.voltage_delta_v!=b->score.voltage_delta_v)return a->score.voltage_delta_v<b->score.voltage_delta_v;
  if(a->vias!=b->vias)return a->vias<b->vias;
  if(a->tracks!=b->tracks)return a->tracks<b->tracks;
  if(a->congestion_cost!=b->congestion_cost)
    return a->congestion_cost<b->congestion_cost;
  if(a->route_cost!=b->route_cost)
    return a->route_cost<b->route_cost;
  return a->expansions<b->expansions;
}
static int32_t route_priority_clamp(int64_t value) {
  if (value > INT32_MAX)
    return INT32_MAX;
  if (value < INT32_MIN)
    return INT32_MIN;
  return (int32_t)value;
}

static RouterStatus route_congestion_init(
    const Board *board, G2Nm pitch, Arena *arena,
    CopperRouteCongestionMap *map) {
  if (!board || !arena || !map || pitch <= 0)
    return ROUTER_ERR_ARGUMENT;
  memset(map, 0, sizeof(*map));
  G2Aabb bounds;
  if (board_bounds(board, &bounds) != BOARD_OK)
    return ROUTER_ERR_GEOMETRY;
  uint64_t dx = (uint64_t)(bounds.max.x - bounds.min.x);
  uint64_t dy = (uint64_t)(bounds.max.y - bounds.min.y);
  uint64_t columns64 = dx / (uint64_t)pitch + 1u;
  uint64_t rows64 = dy / (uint64_t)pitch + 1u;
  if (columns64 == 0u || rows64 == 0u ||
      columns64 > SIZE_MAX || rows64 > SIZE_MAX ||
      columns64 > SIZE_MAX / rows64)
    return ROUTER_ERR_LIMIT;
  size_t columns = (size_t)columns64;
  size_t rows = (size_t)rows64;
  size_t stride = columns * rows;
  size_t layer_count = (size_t)BOARD_LAYER_B_CU + 1u;
  if (layer_count > SIZE_MAX / stride)
    return ROUTER_ERR_LIMIT;
  size_t total = stride * layer_count;
  if (total > SIZE_MAX / sizeof(uint16_t))
    return ROUTER_ERR_LIMIT;
  uint16_t *history = arena_alloc_array(arena, sizeof(*history), total);
  if (!history)
    return ROUTER_ERR_MEMORY;
  memset(history, 0, total * sizeof(*history));
  map->origin = bounds.min;
  map->grid_pitch_nm = pitch;
  map->columns = columns;
  map->rows = rows;
  map->layer_stride = stride;
  map->layer_count = layer_count;
  map->history = history;
  map->has_history = false;
  return ROUTER_OK;
}

static bool route_congestion_point_cell(
    const CopperRouteCongestionMap *map, G2Point point,
    int64_t *column, int64_t *row) {
  if (!map || !column || !row ||
      point.x < map->origin.x || point.y < map->origin.y)
    return false;
  uint64_t dx = (uint64_t)(point.x - map->origin.x);
  uint64_t dy = (uint64_t)(point.y - map->origin.y);
  uint64_t x = dx / (uint64_t)map->grid_pitch_nm;
  uint64_t y = dy / (uint64_t)map->grid_pitch_nm;
  if (x >= map->columns || y >= map->rows)
    return false;
  *column = (int64_t)x;
  *row = (int64_t)y;
  return true;
}

static void route_congestion_stamp_cell(
    CopperRouteCongestionMap *map, BoardLayer layer,
    int64_t column, int64_t row, size_t radius) {
  if (!map || !map->history || (unsigned)layer >= map->layer_count)
    return;
  if (radius > 32u)
    radius = 32u;
  int64_t r = (int64_t)radius;
  for (int64_t oy = -r; oy <= r; ++oy) {
    int64_t y = row + oy;
    if (y < 0 || (uint64_t)y >= map->rows)
      continue;
    for (int64_t ox = -r; ox <= r; ++ox) {
      if ((uint64_t)(ox * ox + oy * oy) > (uint64_t)(r * r))
        continue;
      int64_t x = column + ox;
      if (x < 0 || (uint64_t)x >= map->columns)
        continue;
      size_t cell = (size_t)y * map->columns + (size_t)x;
      size_t index = (size_t)layer * map->layer_stride + cell;
      if (map->history[index] != UINT16_MAX)
        ++map->history[index];
    }
  }
  map->has_history = true;
}

static void route_size_inc(size_t *value) {
  if (value && *value < SIZE_MAX)
    ++*value;
}

static size_t route_congestion_radius(
    const CopperRouteConnection *connection, G2Nm pitch,
    size_t configured) {
  if (configured)
    return configured > 32u ? 32u : configured;
  uint64_t reach = (uint64_t)(connection->trace_width_nm / 2 +
                              connection->trace_width_nm % 2);
  if (connection->clearance_nm > 0)
    reach += (uint64_t)connection->clearance_nm;
  uint64_t radius = reach / (uint64_t)pitch;
  if (reach % (uint64_t)pitch)
    ++radius;
  ++radius; /* one-cell soft halo beyond physical width/clearance */
  if (radius < 1u)
    radius = 1u;
  if (radius > 32u)
    radius = 32u;
  return (size_t)radius;
}

static void route_congestion_stamp_segment(
    CopperRouteCongestionMap *map, BoardLayer layer,
    G2Point a, G2Point b, size_t radius) {
  int64_t x0, y0, x1, y1;
  if (!route_congestion_point_cell(map, a, &x0, &y0) ||
      !route_congestion_point_cell(map, b, &x1, &y1))
    return;
  int64_t dx = x1 >= x0 ? x1 - x0 : x0 - x1;
  int64_t dy = y1 >= y0 ? y1 - y0 : y0 - y1;
  int64_t sx = x0 < x1 ? 1 : -1;
  int64_t sy = y0 < y1 ? 1 : -1;
  int64_t err = dx - dy;
  for (;;) {
    route_congestion_stamp_cell(map, layer, x0, y0, radius);
    if (x0 == x1 && y0 == y1)
      break;
    int64_t twice = err * 2;
    if (twice > -dy) {
      err -= dy;
      x0 += sx;
    }
    if (twice < dx) {
      err += dx;
      y0 += sy;
    }
  }
}

static const CopperRouteConnection *route_connection_for_net(
    const CopperRouteConnection *connections, size_t count, uint32_t net_id) {
  for (size_t i = 0; i < count; ++i)
    if (connections[i].net_id == net_id)
      return &connections[i];
  return NULL;
}

static void route_congestion_accumulate_plan(
    CopperRouteCongestionMap *map, const CopperRoutePlanResult *plan,
    const CopperRouteConnection *connections, size_t connection_count,
    const CopperRoutePlanOptions *options) {
  if (!map || !plan || !plan->branches || !connections || !options)
    return;
  for (size_t i = 0; i < plan->branch_count; ++i) {
    const CopperRouteBranchResult *branch = &plan->branches[i];
    const RouterResult *route = &branch->route;
    if (route->status != ROUTER_OK || !route->points ||
        route->point_count < 2u)
      continue;
    const CopperRouteConnection *connection =
        route_connection_for_net(connections, connection_count,
                                 branch->net_id);
    if (!connection)
      continue;
    size_t radius = route_congestion_radius(
        connection, map->grid_pitch_nm,
        options->congestion_influence_cells);
    for (size_t p = 1; p < route->point_count; ++p) {
      BoardLayer layer_a = route->point_layers
          ? route->point_layers[p - 1u] : options->layer;
      BoardLayer layer_b = route->point_layers
          ? route->point_layers[p] : options->layer;
      if (layer_a == layer_b) {
        route_congestion_stamp_segment(
            map, layer_a, route->points[p - 1u], route->points[p], radius);
      } else {
        int64_t x, y;
        if (route_congestion_point_cell(
                map, route->points[p], &x, &y)) {
          route_congestion_stamp_cell(map, layer_a, x, y, radius);
          route_congestion_stamp_cell(map, layer_b, x, y, radius);
        }
      }
    }
  }
}

static void route_congestion_measure_cell(
    const CopperRouteCongestionMap *map, BoardLayer layer,
    int64_t column, int64_t row, uint64_t *score,
    size_t *congested_cells) {
  if (!map || !map->history || (unsigned)layer >= map->layer_count ||
      column < 0 || row < 0 ||
      (uint64_t)column >= map->columns ||
      (uint64_t)row >= map->rows)
    return;
  size_t cell = (size_t)row * map->columns + (size_t)column;
  uint16_t usage = map->history[(size_t)layer * map->layer_stride + cell];
  if (!usage)
    return;
  if (*score > UINT64_MAX - usage)
    *score = UINT64_MAX;
  else
    *score += usage;
  if (*congested_cells < SIZE_MAX)
    ++*congested_cells;
}

static uint64_t route_congestion_measure_path(
    const CopperRouteCongestionMap *map, const RouterResult *route,
    BoardLayer default_layer, size_t *out_congested_cells) {
  uint64_t score = 0u;
  size_t congested = 0u;
  if (!map || !map->history || !route || !route->points ||
      route->point_count == 0u)
    return 0u;
  for (size_t p = 0; p < route->point_count; ++p) {
    BoardLayer layer = route->point_layers
        ? route->point_layers[p] : default_layer;
    int64_t x1, y1;
    if (!route_congestion_point_cell(map, route->points[p], &x1, &y1))
      continue;
    if (p == 0u) {
      route_congestion_measure_cell(
          map, layer, x1, y1, &score, &congested);
      continue;
    }
    BoardLayer previous_layer = route->point_layers
        ? route->point_layers[p - 1u] : default_layer;
    int64_t x0, y0;
    if (!route_congestion_point_cell(map, route->points[p - 1u], &x0, &y0)) {
      route_congestion_measure_cell(
          map, layer, x1, y1, &score, &congested);
      continue;
    }
    if (previous_layer != layer) {
      route_congestion_measure_cell(
          map, previous_layer, x1, y1, &score, &congested);
      route_congestion_measure_cell(
          map, layer, x1, y1, &score, &congested);
      continue;
    }
    int64_t dx = x1 >= x0 ? x1 - x0 : x0 - x1;
    int64_t dy = y1 >= y0 ? y1 - y0 : y0 - y1;
    int64_t sx = x0 < x1 ? 1 : -1;
    int64_t sy = y0 < y1 ? 1 : -1;
    int64_t err = dx - dy;
    for (;;) {
      route_congestion_measure_cell(
          map, layer, x0, y0, &score, &congested);
      if (x0 == x1 && y0 == y1)
        break;
      int64_t twice = err * 2;
      if (twice > -dy) {
        err -= dy;
        x0 += sx;
      }
      if (twice < dx) {
        err += dx;
        y0 += sy;
      }
    }
  }
  if (out_congested_cells)
    *out_congested_cells += congested;
  return score;
}

static int32_t route_priority_for_strategy(
    const CopperRouteConnection *connection,
    size_t input_index,
    size_t connection_count,
    uint16_t failure_history,
    unsigned strategy) {
  int64_t priority = connection->priority;
  switch (strategy) {
    case 0u:
      break; /* preserve caller's original electrical priority */
    case 1u:
      priority += (int64_t)failure_history * 100000;
      priority += (int64_t)(connection->terminal_count > 10000u
                                ? 10000u : connection->terminal_count) * 100;
      break; /* repeatedly blocked / high fanout first */
    case 2u:
      priority += (int64_t)(connection->terminal_count > 1000000u
                                ? 1000000u : connection->terminal_count) * 1000;
      break; /* high fanout first */
    case 3u:
      priority += connection->trace_width_nm / 1000;
      break; /* wide/high-current routes first */
    case 4u:
      priority += (int64_t)(connection_count - input_index);
      break; /* reverse stable input order */
    default: {
      size_t fan = connection->terminal_count;
      if (fan >= 999999u)
        fan = 999999u;
      priority += 1000000 / (int64_t)(fan + 1u);
      break; /* low fanout first */
    }
  }
  return route_priority_clamp(priority);
}

static size_t route_congestion_count_used(
    const CopperRouteCongestionMap *map) {
  if (!map || !map->history)
    return 0u;
  size_t total = map->layer_stride * map->layer_count;
  size_t count = 0u;
  for (size_t i = 0; i < total; ++i)
    if (map->history[i] != 0u)
      ++count;
  return count;
}

RouterStatus copper_route_search(
    const Board *board,
    const CopperRouteConnection *connections,
    size_t connection_count,
    const CopperRoutePlanOptions *options,
    size_t passes,
    bool try_wider,
    CopperRouteEvaluator evaluator,
    void *evaluator_context,
    Arena *result_arena,
    CopperRouteSearchResult *out) {
  if (!out)
    return ROUTER_ERR_ARGUMENT;
  memset(out, 0, sizeof(*out));
  out->selected = SIZE_MAX;

  if (!board || (!connections && connection_count) || !options ||
      !result_arena || passes == 0u ||
      passes > COPPER_ROUTE_MAX_TRIALS ||
      connection_count > INT32_MAX ||
      !options->max_total_expanded_nodes)
    return ROUTER_ERR_ARGUMENT;

  Arena work_arena;
  arena_init(&work_arena, 65536u);

  uint16_t *failure_history = connection_count
      ? arena_alloc_array(&work_arena, sizeof(*failure_history),
                          connection_count)
      : NULL;
  if (connection_count && !failure_history) {
    arena_destroy(&work_arena);
    return ROUTER_ERR_MEMORY;
  }
  if (connection_count)
    memset(failure_history, 0,
           connection_count * sizeof(*failure_history));

  CopperRouteCongestionMap congestion;
  RouterStatus congestion_status = route_congestion_init(
      board, options->grid_pitch_nm, &work_arena, &congestion);
  if (congestion_status != ROUTER_OK) {
    arena_destroy(&work_arena);
    return congestion_status;
  }

  const uint64_t base_penalty = options->congestion_penalty
      ? options->congestion_penalty
      : 20u;

  for (size_t iteration = 0; iteration < passes; ++iteration) {
    Arena trial_arena;
    arena_init(&trial_arena, 65536u);

    CopperRouteConnection *trial_connections = connection_count
        ? arena_alloc_array(&trial_arena, sizeof(*trial_connections),
                            connection_count)
        : NULL;
    if (connection_count && !trial_connections) {
      arena_destroy(&trial_arena);
      arena_destroy(&work_arena);
      return ROUTER_ERR_MEMORY;
    }
    if (connection_count)
      memcpy(trial_connections, connections,
             connection_count * sizeof(*trial_connections));

    unsigned strategy = (unsigned)(iteration % 6u);
    for (size_t i = 0; i < connection_count; ++i) {
      trial_connections[i].priority = route_priority_for_strategy(
          &connections[i], i, connection_count,
          failure_history[i], strategy);

      /* Optional legacy fallback: widening is still explicit and bounded. */
      if (try_wider && iteration >= 4u &&
          trial_connections[i].trace_width_nm <= G2_COORD_MAX_NM / 2) {
        trial_connections[i].trace_width_nm *= 2;
      }
    }

    CopperRoutePlanOptions trial_options = *options;
    trial_options.continue_after_failure = true;
    trial_options.congestion_map = &congestion;

    uint64_t multiplier = 1u + (uint64_t)(iteration / 2u);
    trial_options.congestion_penalty =
        base_penalty > UINT64_MAX / multiplier
            ? UINT64_MAX
            : base_penalty * multiplier;

    CopperRoutePlanResult plan;
    RouterStatus plan_status = copper_route_plan(
        board, trial_connections, connection_count,
        &trial_options, &trial_arena, &plan);

    CopperRouteTrial *trial = &out->trials[out->trial_count++];
    trial->status = plan_status;
    trial->strategy = strategy;
    trial->tracks = plan.generated_track_count;
    trial->vias = plan.generated_via_count;
    trial->expansions = plan.expanded_nodes_total;

    if (plan_status != ROUTER_OK &&
        plan_status != ROUTER_ERR_NO_PATH &&
        plan_status != ROUTER_ERR_LIMIT &&
        plan_status != ROUTER_ERR_UNVERIFIED &&
        plan_status != ROUTER_ERR_SKIPPED) {
      arena_destroy(&trial_arena);
      arena_destroy(&work_arena);
      return plan_status;
    }

    for (size_t i = 0; i < plan.net_count; ++i) {
      size_t source_index = plan.nets[i].source_connection_index;
      if (plan.nets[i].status != ROUTER_OK &&
          source_index < connection_count &&
          failure_history[source_index] != UINT16_MAX) {
        ++failure_history[source_index];
      }
    }

    for (size_t i = 0; i < plan.branch_count; ++i) {
      const RouterResult *route = &plan.branches[i].route;
      if (route->status != ROUTER_OK)
        continue;

      if (trial->route_cost > UINT64_MAX - route->cost)
        trial->route_cost = UINT64_MAX;
      else
        trial->route_cost += route->cost;

      size_t congested_cells = 0u;
      uint64_t congestion_score = route_congestion_measure_path(
          &congestion, route, options->layer, &congested_cells);
      if (trial->congestion_cost > UINT64_MAX - congestion_score)
        trial->congestion_cost = UINT64_MAX;
      else
        trial->congestion_cost += congestion_score;

      if (trial->congested_cells > SIZE_MAX - congested_cells)
        trial->congested_cells = SIZE_MAX;
      else
        trial->congested_cells += congested_cells;
    }

    Board candidate;
    BoardDiag diagnostics = {0};
    CopperConnectivityReport connectivity;
    if (copy_board(board, &plan, &trial_arena, &candidate) &&
        board_validate(&candidate, &diagnostics) == BOARD_OK &&
        copper_connectivity_analyze(
            &candidate, NULL, &trial_arena, NULL, &connectivity) ==
            COPPER_CONNECTIVITY_OK) {

      for (size_t i = 0; i < connectivity.count; ++i) {
        const CopperNetConnectivity *net = &connectivity.nets[i];
        if (net->status != REPORT_PASS &&
            (net->pad_count >= 2u ||
             net->orphan_conductor_components ||
             net->status == REPORT_INVALID_INPUT ||
             net->status == REPORT_FAIL)) {
          route_size_inc(&trial->unresolved);
        }
      }
      if (trial->unresolved <= SIZE_MAX - connectivity.unknown_net_object_count)
        trial->unresolved += connectivity.unknown_net_object_count;
      else
        trial->unresolved = SIZE_MAX;

      trial->complete = plan.complete && trial->unresolved == 0u;
      trial->score.eligible = true;
      if (evaluator &&
          (!trial->complete ||
           !evaluator(&candidate, &trial_arena,
                      evaluator_context, &trial->score))) {
        trial->score.eligible = false;
      }
      trial->eligible = trial->score.eligible &&
          isfinite(trial->score.loss_w) &&
          isfinite(trial->score.voltage_delta_v);

      if (trial->eligible &&
          (out->selected == SIZE_MAX ||
           better(trial, &out->trials[out->selected]))) {
        if (!save_plan(board, &plan, result_arena, out)) {
          arena_destroy(&trial_arena);
          arena_destroy(&work_arena);
          return ROUTER_ERR_MEMORY;
        }
        out->selected = iteration;
        out->plan.complete = trial->complete;
      }
    }

    /* Full rip-up: candidate copper is discarded after this pass. Only
     * congestion history survives, so every new plan starts from `board`. */
    route_congestion_accumulate_plan(
        &congestion, &plan, trial_connections,
        connection_count, &trial_options);

    ++out->reroute_iterations;
    arena_destroy(&trial_arena);
  }

  out->congestion_cells_used =
      route_congestion_count_used(&congestion);

  RouterStatus result = out->selected == SIZE_MAX
      ? ROUTER_ERR_NO_PATH
      : (out->plan.complete ? ROUTER_OK : ROUTER_ERR_NO_PATH);

  arena_destroy(&work_arena);
  return result;
}

