#ifndef COPPER_PCB_POST_LAYOUT_H
#define COPPER_PCB_POST_LAYOUT_H

#include "board.h"
#include "circuit.h"
#include "mna.h"
#include "electrical_analysis.h"
#include "pcb_network.h"
#include "topology.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct EngineeringComponentBinding;

typedef enum CopperPcbPostLayoutStatus {
  COPPER_PCB_POST_LAYOUT_OK = 0,
  COPPER_PCB_POST_LAYOUT_PARTIAL,
  COPPER_PCB_POST_LAYOUT_ERR_ARGUMENT,
  COPPER_PCB_POST_LAYOUT_ERR_MEMORY,
  COPPER_PCB_POST_LAYOUT_ERR_CONNECTIVITY,
  COPPER_PCB_POST_LAYOUT_ERR_NETWORK,
  COPPER_PCB_POST_LAYOUT_ERR_MAPPING,
  COPPER_PCB_POST_LAYOUT_ERR_OPEN_NET,
  COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT,
  COPPER_PCB_POST_LAYOUT_ERR_SIMULATION
} CopperPcbPostLayoutStatus;

typedef struct CopperPcbPostLayoutOptions {
  size_t max_contacts;
  size_t max_nodes;
  size_t max_branches;
  CopperPcbPhysicsConfig physics;
  MnaOptions mna;
} CopperPcbPostLayoutOptions;

typedef struct CopperPcbPostLayoutTerminal {
  const char *reference;
  const char *pin;
  const char *net_name;
  const char *footprint_pad;
  uint32_t board_pad_index;
  uint32_t network_node_id;
  double schematic_voltage_v;
  double post_layout_voltage_v;
  double absolute_voltage_delta_v;
} CopperPcbPostLayoutTerminal;

typedef struct CopperPcbPostLayoutResult {
  CopperPcbPostLayoutStatus status;
  CopperPcbNetworkCoverage network_coverage;
  CopperConnectivityReport connectivity;
  CopperPcbNetwork network;
  Circuit circuit;
  MnaOperatingPoint operating_point; /* compatibility view of analysis.dc */
  CopperElectricalAnalysisResult electrical_analysis;
  CopperPcbPostLayoutTerminal *terminals;
  size_t terminal_count;
  size_t *branch_element_indices;
  size_t branch_count;
  size_t simulated_branch_count;
  size_t unmapped_terminal_count;
  size_t disconnected_net_count;
  size_t orphan_copper_component_count;
  double maximum_terminal_voltage_delta_v;
  double total_copper_loss_w;
  bool has_terminal_voltage_delta;
  bool converged;
  bool used_upper_resistance_bounds;
  const char *message;
} CopperPcbPostLayoutResult;

void copper_pcb_post_layout_options_init(CopperPcbPostLayoutOptions *options);

/* Build exact board connectivity and its resistive copper network, map every
 * schematic terminal to a physical pad/network node, re-home the existing
 * component circuit elements onto those physical nodes, append one resistor
 * per supported copper branch, and solve DC MNA.
 *
 * The solve uses each branch's outward-rounded upper resistance bound. This
 * is a conservative per-branch resistance input, not a mathematical interval
 * solution of the nonlinear circuit. Unsupported network coverage is returned
 * as PARTIAL and is never silently replaced by a short/open circuit.
 */
CopperPcbPostLayoutStatus copper_pcb_post_layout_solve(
    Arena *arena, const Board *board, const CopperTopology *topology,
    const struct EngineeringComponentBinding *bindings, size_t binding_count,
    const Circuit *logical_circuit,
    const MnaOperatingPoint *logical_operating_point,
    const uint32_t *logical_net_nodes, size_t logical_net_node_count,
    const CopperPcbPostLayoutOptions *options,
    CopperPcbPostLayoutResult *out);

const char *copper_pcb_post_layout_status_name(
    CopperPcbPostLayoutStatus status);

#ifdef __cplusplus
}
#endif
#endif
