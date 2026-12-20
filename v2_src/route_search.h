#ifndef COPPER_ROUTE_SEARCH_H
#define COPPER_ROUTE_SEARCH_H
#include "router.h"
/* A bounded negotiated-congestion search. Each iteration rips up all generated
 * trial copper and reroutes from the immutable original board. Soft history
 * increases the cost of repeatedly occupied routing corridors; physical DRC
 * collisions remain hard blockers and the evaluator remains the acceptance gate. */
typedef struct CopperRouteScore {
  bool eligible; /* evaluator may reject even a connected candidate */
  size_t unverified;
  double loss_w, voltage_delta_v;
} CopperRouteScore;
typedef bool (*CopperRouteEvaluator)(const Board *, Arena *, void *, CopperRouteScore *);
typedef struct CopperRouteTrial {
  RouterStatus status;
  size_t unresolved, tracks, vias, expansions;
  uint64_t route_cost;
  uint64_t congestion_cost;
  size_t congested_cells;
  bool complete, eligible;
  CopperRouteScore score;
  unsigned strategy;
} CopperRouteTrial;
#define COPPER_ROUTE_MAX_TRIALS 16u
typedef struct CopperRouteSearchResult {
  CopperRouteTrial trials[COPPER_ROUTE_MAX_TRIALS];
  size_t trial_count, selected; /* SIZE_MAX if no usable candidate */
  CopperRoutePlanResult plan;
  Board board;
  size_t reroute_iterations;
  size_t congestion_cells_used;
} CopperRouteSearchResult;
/* Allocates the returned candidate and copies plan evidence into result arena.
 * Trial budgets are per attempt; maximum total = passes * per-attempt budget.
 * A callback must not retain scratch-arena pointers. No eligible candidate is
 * ROUTER_ERR_NO_PATH, even when geometry alone was connectable. */
RouterStatus copper_route_search(const Board *, const CopperRouteConnection *,
  size_t, const CopperRoutePlanOptions *, size_t passes, bool try_wider,
  CopperRouteEvaluator, void *, Arena *, CopperRouteSearchResult *);
/* Indexed physical pad grouping, independent of MCU/part names. Includes every
 * pad of each nonzero net, excluding singleton nets (checked separately). */
RouterStatus copper_route_connections_from_board(const Board *, G2Nm width,
  G2Nm clearance, Arena *, CopperRouteConnection **, size_t *);
#endif
