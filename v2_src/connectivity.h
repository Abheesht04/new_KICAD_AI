#ifndef COPPER_CONNECTIVITY_H
#define COPPER_CONNECTIVITY_H

#include "board.h"
#include "board_object_ref.h"
#include "report.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperNetPurpose {
  COPPER_NET_PURPOSE_UNSPECIFIED = 0,
  COPPER_NET_PURPOSE_FUNCTIONAL,
  COPPER_NET_PURPOSE_POWER,
  COPPER_NET_PURPOSE_TEST_POINT,
  COPPER_NET_PURPOSE_RESERVED
} CopperNetPurpose;

typedef struct CopperNetConnectivityPolicy {
  uint32_t net_id;
  CopperNetPurpose purpose;
} CopperNetConnectivityPolicy;

typedef struct CopperConnectivityOptions {
  const CopperNetConnectivityPolicy *policies;
  size_t policy_count;
} CopperConnectivityOptions;

typedef struct CopperNetConnectivity {
  uint32_t net_id;
  const char *net_name;
  ReportStatus status;
  const char *reason_code;
  size_t pad_count;
  size_t conductor_count;
  size_t connected_components;
  size_t pad_components;
  size_t orphan_conductor_components;
  size_t unsupported_objects;
} CopperNetConnectivity;

typedef struct CopperConnectivityReport {
  CopperNetConnectivity *nets;
  size_t count;
  size_t capacity;
  size_t pass_count;
  size_t fail_count;
  size_t unverified_count;
  size_t not_applicable_count;
  size_t invalid_input_count;
  size_t warning_count;
  size_t unknown_net_object_count;
} CopperConnectivityReport;

typedef struct CopperConnectivityGraphNode {
  CopperBoardObjectRef object;

  uint32_t net_id;
  BoardLayerMask layer_mask;

  /*
   * Lowest graph-node index in the same connected component.
   * Valid only for this exact board snapshot.
   */
  uint32_t component_id;

  bool geometry_supported;
} CopperConnectivityGraphNode;

typedef struct CopperConnectivityGraphContact {
  uint32_t node_a;
  uint32_t node_b;

  uint32_t net_id;

  /*
   * Layers on which the two objects physically contact.
   */
  BoardLayerMask common_layers;
} CopperConnectivityGraphContact;

typedef struct CopperConnectivityGraph {
  CopperConnectivityGraphNode *nodes;
  size_t node_count;
  size_t node_capacity;

  CopperConnectivityGraphContact *contacts;
  size_t contact_count;
  size_t contact_capacity;

  size_t dropped_contact_count;
  size_t unsupported_object_count;

  bool geometry_complete;
  bool contacts_complete;
  bool complete;
} CopperConnectivityGraph;

typedef enum CopperConnectivityStatus {
  COPPER_CONNECTIVITY_OK = 0,
  COPPER_CONNECTIVITY_ERR_ARGUMENT,
  COPPER_CONNECTIVITY_ERR_MEMORY,
  COPPER_CONNECTIVITY_ERR_GEOMETRY,
  COPPER_CONNECTIVITY_ERR_CAPACITY
} CopperConnectivityStatus;

/*
 * Build physical per-net connectivity from supported pads, straight tracks,
 * plated vias, circular arc tracks, filled-zone islands and supported custom
 * pad primitives. Exact G2 predicates are used for supported geometry,
 * including arc-to-circle/capsule/polygon/rounded-rectangle/arc contacts.
 * Supporting-circle intersections with fractional coordinates are handled
 * symbolically when finite-sweep membership can be proven; fractional arc
 * circumcentres, Bezier custom-pad primitives, non-cardinal trapezoid
 * transforms and other unresolved geometry remain UNVERIFIED.
 *
 * Unfilled/legacy zones and malformed fill polygons also remain UNVERIFIED.
 * Filled polygons are the imported KiCad fill result; Copper does not
 * independently recompute zone thermal/clearance/refill semantics.
 *
 * A net with one pad is handled by policy: TEST_POINT and RESERVED are PASS
 * with warning; FUNCTIONAL and POWER are FAIL; UNSPECIFIED is UNVERIFIED.
 * Every per-net result is also appended to `findings` using
 * `connectivity.complete`.
 *
 * A deterministic BVH broad phase filters candidate object pairs before exact
 * predicates. Dense/degenerate cases may still require O(N^2) pair work; the
 * broad phase must not change the resulting connectivity verdicts.
 */
CopperConnectivityStatus copper_connectivity_analyze(
    const Board *board, const CopperConnectivityOptions *options, Arena *arena,
    CopperReport *findings, CopperConnectivityReport *out);

/* Exact single-shape copper outline; unsupported custom/rotation returns false. */
bool copper_board_pad_shape(const BoardPad *pad, G2Shape *out);

const char *copper_net_purpose_name(CopperNetPurpose purpose);

CopperConnectivityStatus copper_connectivity_analyze_with_graph(
    const Board *board, const CopperConnectivityOptions *options, Arena *arena,
    CopperReport *findings, CopperConnectivityReport *out,
    size_t max_contact_count, CopperConnectivityGraph *graph);

#ifdef __cplusplus
}
#endif
#endif
