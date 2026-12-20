
#ifndef COPPER_PCB_NETWORK_H
#define COPPER_PCB_NETWORK_H

#include "board.h"
#include "board_object_ref.h"
#include "connectivity.h"
#include "pcb_physics.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperPcbNetworkStatus {

  PCB_NETWORK_OK = 0,
  PCB_NETWORK_PARTIAL,

  PCB_NETWORK_ERR_ARGUMENT,
  PCB_NETWORK_ERR_MEMORY,
  PCB_NETWORK_ERR_GEOMETRY,
  PCB_NETWORK_ERR_CAPACITY

} CopperPcbNetworkStatus;

typedef enum CopperPcbNetworkCoverage {

  PCB_NETWORK_COMPLETE = 0,
  PCB_NETWORK_PARTIAL_COVERAGE,
  PCB_NETWORK_UNVERIFIED

} CopperPcbNetworkCoverage;

typedef enum CopperPcbNetworkNodeKind {

  PCB_NETWORK_NODE_INVALID = 0,

  PCB_NETWORK_NODE_PAD_TERMINAL,
  PCB_NETWORK_NODE_TRACK_ENDPOINT,
  PCB_NETWORK_NODE_JUNCTION,
  PCB_NETWORK_NODE_VIA_LAND,
  PCB_NETWORK_NODE_ZONE_CONTACT

} CopperPcbNetworkNodeKind;

typedef enum CopperPcbNetworkBranchKind {

  PCB_NETWORK_BRANCH_INVALID = 0,

  PCB_NETWORK_BRANCH_TRACK,
  PCB_NETWORK_BRANCH_ARC_TRACK,
  PCB_NETWORK_BRANCH_VIA_BARREL,
  PCB_NETWORK_BRANCH_ZONE,
  PCB_NETWORK_BRANCH_CONTACT,
  PCB_NETWORK_BRANCH_PAD_PLATING

} CopperPcbNetworkBranchKind;

typedef struct CopperPcbNetworkNode {

  uint32_t node_id;
  uint32_t net_id;

  BoardLayer layer;

  G2Point position;
  bool has_exact_position;

  CopperPcbNetworkNodeKind kind;

  CopperBoardObjectRef source_object;

  bool is_terminal;
  bool is_junction;

  size_t incident_branch_count;
  size_t merged_object_count;

} CopperPcbNetworkNode;

typedef struct CopperPcbNetworkBranch {

  uint32_t branch_id;

  uint32_t node_a;
  uint32_t node_b;

  uint32_t net_id;
  BoardLayer layer;
  /* Layers traversed by multi-layer plating/barrel branches. */
  BoardLayerMask layer_mask;

  CopperPcbNetworkBranchKind kind;

  CopperBoardObjectRef source_object;

  uint64_t length_lower_nm;
  uint64_t length_upper_nm;

  uint64_t width_nm;
  uint64_t thickness_nm;

  /*
   * Outward-rounded interval.
   * Units: pico-ohms.
   */
  uint64_t resistance_lower_pico_ohm;
  uint64_t resistance_upper_pico_ohm;

  bool has_resistance;
  bool geometry_exact;

} CopperPcbNetworkBranch;

typedef struct CopperPcbNetwork {

  CopperPcbNetworkNode *nodes;
  size_t node_count;
  size_t node_capacity;

  CopperPcbNetworkBranch *branches;
  size_t branch_count;
  size_t branch_capacity;

  size_t unresolved_junction_count;
  size_t unsupported_branch_count;

  CopperPcbNetworkCoverage coverage;

  bool topology_complete;
  bool electrical_parameters_complete;
  bool complete;

  size_t unresolved_contact_count;
  size_t unsupported_geometry_count;

  /* Track/track centreline contacts. Exact integer-coordinate point contacts
   * are split into resistance branches; fractional points, overlaps and
   * stroke-only contacts remain unresolved and keep coverage unverified. */
  size_t centerline_point_contact_count;
  size_t centerline_overlap_contact_count;
  size_t stroke_only_contact_count;

  bool contact_graph_complete;
  bool exact_junctions_complete;

} CopperPcbNetwork;

typedef struct CopperPcbNetworkOptions {

  size_t max_nodes;
  size_t max_branches;

  bool require_complete_contact_graph;

  CopperPcbPhysicsConfig physics;

} CopperPcbNetworkOptions;

CopperPcbNetworkStatus
copper_pcb_network_build(const Board *board,
                         const CopperConnectivityGraph *connectivity,
                         const CopperPcbNetworkOptions *options, Arena *arena,
                         CopperPcbNetwork *out);

const char *copper_pcb_network_status_name(CopperPcbNetworkStatus status);
const char *copper_pcb_network_coverage_name(CopperPcbNetworkCoverage coverage);
const char *copper_pcb_network_branch_kind_name(CopperPcbNetworkBranchKind kind);

#ifdef __cplusplus
}
#endif

#endif
