#ifndef COPPER_ROUTER_H
#define COPPER_ROUTER_H
#include "board.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct CopperRouteConnection {
  uint32_t net_id;

  /*
   * Borrowed array of Board.pad indices.
   * The caller retains ownership.
   * All indices must reference pads belonging to net_id.
   */
  const uint32_t *terminal_pad_indices;
  size_t terminal_count;

  int32_t priority;

  G2Nm trace_width_nm;
  G2Nm clearance_nm;
} CopperRouteConnection;

typedef enum {
  ROUTER_OK = 0,
  ROUTER_ERR_ARGUMENT = -1,
  ROUTER_ERR_MEMORY = -2,
  ROUTER_ERR_RANGE = -3,
  ROUTER_ERR_NO_PATH = -4,
  ROUTER_ERR_UNVERIFIED = -5,
  ROUTER_ERR_GEOMETRY = -6,
  ROUTER_ERR_LIMIT = -7,
  ROUTER_ERR_SKIPPED = -8
} RouterStatus;

/* Read-only congestion history in board-space grid coordinates. History is
 * indexed by [layer][row][column] and contains soft route pressure from prior
 * complete routing trials. It never changes geometric collision rules. */
typedef struct CopperRouteCongestionMap {
  G2Point origin;
  G2Nm grid_pitch_nm;
  size_t columns;
  size_t rows;
  size_t layer_stride; /* columns * rows */
  size_t layer_count;  /* normally BOARD_LAYER_COUNT */
  uint16_t *history;
  bool has_history;
} CopperRouteCongestionMap;

typedef struct {
  BoardLayer layer;
  uint32_t net;
  G2Nm grid_pitch_nm;
  G2Nm trace_width_nm;
  G2Nm clearance_nm;
  G2Nm edge_clearance_nm;
  size_t max_cells;
  size_t max_expanded_nodes;
  const CopperRouteCongestionMap *congestion_map;
  uint64_t congestion_penalty; /* cost units per history count */
} RouterOptions;

typedef struct {
  RouterStatus status;
  G2Point *points;
  size_t point_count;
  size_t expanded_nodes;
  uint64_t cost;
  char message[160];
  BoardLayer *point_layers; /* NULL for legacy single-layer paths */
} RouterResult;

typedef struct CopperRoutePlanOptions {
  /* Explicit layer for legacy mode; auto uses the declared copper stackup. */
  BoardLayer layer;

  G2Nm grid_pitch_nm;
  G2Nm edge_clearance_nm;

  size_t max_cells_per_route;
  size_t max_total_expanded_nodes;
  size_t max_total_route_segments;

  bool continue_after_failure;
  bool two_layer; /* ABI name retained: auto multilayer wavefront, through-vias */
  G2Nm via_size_nm, via_drill_nm;
  uint64_t via_cost; /* in grid step cost units; 0 selects 80 */

  /* Optional soft history from previous full-board routing trials. */
  const CopperRouteCongestionMap *congestion_map;
  uint64_t congestion_penalty;
  size_t congestion_influence_cells; /* 0 selects width/clearance-derived */
} CopperRoutePlanOptions;

typedef struct CopperRouteBranchResult {
  uint32_t net_id;

  uint32_t source_pad_index;
  uint32_t target_pad_index;

  RouterResult route;
} CopperRouteBranchResult;

typedef struct CopperRouteNetResult {
  uint32_t net_id;
  size_t source_connection_index;

  RouterStatus status;

  size_t first_branch;
  size_t branch_count;

  size_t terminal_count;
  size_t routed_terminal_count;
} CopperRouteNetResult;

typedef struct CopperRoutePlanResult {
  CopperRouteNetResult *nets;
  size_t net_count;

  CopperRouteBranchResult *branches;
  size_t branch_count;

  size_t expanded_nodes_total;
  /* Arena-owned generated segments only; original Board tracks are excluded. */
  BoardTrack *generated_tracks;
  size_t generated_track_count;
  size_t failed_net_count;
  BoardVia *generated_vias;
  size_t generated_via_count;

  bool complete;
} CopperRoutePlanResult;

/* Deterministic 8-neighbour A*. Unsupported copper geometry fails closed. */
RouterStatus copper_route_astar(const Board *board, G2Point start, G2Point goal,
                                const RouterOptions *options, Arena *arena,
                                RouterResult *out);

RouterStatus copper_route_plan(const Board *board,
                               const CopperRouteConnection *connections,
                               size_t connection_count,
                               const CopperRoutePlanOptions *options,
                               Arena *arena, CopperRoutePlanResult *out);
#endif
