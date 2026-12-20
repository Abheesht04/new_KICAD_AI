#include "pcb_post_layout.h"

#include "connectivity.h"
#include "engineering_loop.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const EngineeringComponentBinding *post_binding_find(
    const EngineeringComponentBinding *bindings, size_t count,
    const char *reference) {
  for (size_t i = 0u; i < count; ++i) {
    if (bindings[i].reference != NULL && reference != NULL &&
        strcmp(bindings[i].reference, reference) == 0)
      return &bindings[i];
  }
  return NULL;
}

static const BoardFootprint *post_find_footprint(
    const Board *board, const char *reference, size_t *out_index) {
  if (board == NULL || reference == NULL || out_index == NULL)
    return NULL;
  for (size_t i = 0u; i < board->footprint_count; ++i) {
    const BoardFootprint *footprint = &board->footprints[i];
    if (footprint->reference != NULL &&
        strcmp(footprint->reference, reference) == 0) {
      *out_index = i;
      return footprint;
    }
  }
  return NULL;
}

static const BoardPad *post_find_pad(const Board *board, size_t footprint_index,
                                     const char *pad_number,
                                     uint32_t *out_index) {
  if (board == NULL || pad_number == NULL || out_index == NULL ||
      footprint_index >= board->footprint_count)
    return NULL;
  const BoardFootprint *footprint = &board->footprints[footprint_index];
  if ((size_t)footprint->first_pad > board->pad_count ||
      (size_t)footprint->pad_count >
          board->pad_count - (size_t)footprint->first_pad)
    return NULL;
  for (size_t i = 0u; i < footprint->pad_count; ++i) {
    size_t index = (size_t)footprint->first_pad + i;
    const BoardPad *pad = &board->pads[index];
    if (pad->number != NULL && strcmp(pad->number, pad_number) == 0) {
      if (index > UINT32_MAX)
        return NULL;
      *out_index = (uint32_t)index;
      return pad;
    }
  }
  return NULL;
}

static const BoardNet *post_find_net(const Board *board, uint32_t net_id) {
  if (board == NULL || net_id == 0u)
    return NULL;
  for (size_t i = 0u; i < board->net_count; ++i)
    if (board->nets[i].id == net_id)
      return &board->nets[i];
  return NULL;
}

static const char *post_terminal_pad_number(
    const CopperTopologyTerminal *terminal,
    const EngineeringComponentBinding *binding) {
  if (terminal == NULL)
    return NULL;
  if (terminal->footprint_pad != NULL &&
      terminal->footprint_pad[0] != '\0')
    return terminal->footprint_pad;
  if (binding == NULL || binding->part == NULL || terminal->number == NULL)
    return NULL;
  for (size_t i = 0u; i < binding->part->pin_count; ++i) {
    const PartPinMap *map = &binding->part->pins[i];
    if (map->symbol_pin != NULL && map->footprint_pad != NULL &&
        strcmp(map->symbol_pin, terminal->number) == 0 &&
        map->footprint_pad[0] != '\0')
      return map->footprint_pad;
  }
  return NULL;
}

static bool post_pad_layer(const BoardPad *pad, BoardLayer *out_layer) {
  if (pad == NULL || out_layer == NULL)
    return false;
  if ((pad->layers & BOARD_LAYER_BIT(BOARD_LAYER_F_CU)) != 0u) {
    *out_layer = BOARD_LAYER_F_CU;
    return true;
  }
  for (unsigned i = 0u; i < (unsigned)BOARD_LAYER_COUNT; ++i) {
    BoardLayer layer = (BoardLayer)i;
    if (board_layer_is_copper(layer) &&
        (pad->layers & BOARD_LAYER_BIT(layer)) != 0u) {
      *out_layer = layer;
      return true;
    }
  }
  return false;
}

static bool post_find_network_node(const CopperPcbNetwork *network,
                                   const BoardPad *pad, uint32_t net_id,
                                   uint32_t *out_node) {
  BoardLayer layer;
  if (network == NULL || pad == NULL || out_node == NULL ||
      !post_pad_layer(pad, &layer))
    return false;
  size_t matches = 0u;
  uint32_t found = UINT32_MAX;
  for (size_t i = 0u; i < network->node_count; ++i) {
    const CopperPcbNetworkNode *node = &network->nodes[i];
    if (node->net_id == net_id && node->layer == layer &&
        node->position.x == pad->pos.x && node->position.y == pad->pos.y) {
      if (i > UINT32_MAX)
        return false;
      found = (uint32_t)i;
      ++matches;
    }
  }
  if (matches != 1u)
    return false;
  *out_node = found;
  return true;
}

static uint32_t post_root(uint32_t *parents, uint32_t node) {
  uint32_t root = node;
  while (parents[root] != root)
    root = parents[root];
  while (parents[node] != node) {
    uint32_t next = parents[node];
    parents[node] = root;
    node = next;
  }
  return root;
}

static bool post_union(uint32_t *parents, uint32_t a, uint32_t b) {
  uint32_t root_a = post_root(parents, a);
  uint32_t root_b = post_root(parents, b);
  if (root_a == root_b)
    return false;
  if (root_a < root_b)
    parents[root_b] = root_a;
  else
    parents[root_a] = root_b;
  return true;
}

static size_t post_element_pin_count(CircuitElementKind kind) {
  switch (kind) {
  case CIRCUIT_RESISTOR:
  case CIRCUIT_CAPACITOR:
  case CIRCUIT_INDUCTOR:
  case CIRCUIT_VOLTAGE_SOURCE:
  case CIRCUIT_CURRENT_SOURCE:
  case CIRCUIT_DIODE:
    return 2u;
  case CIRCUIT_BJT:
  case CIRCUIT_JFET:
    return 3u;
  case CIRCUIT_MOSFET:
  case CIRCUIT_VCVS:
  case CIRCUIT_VCCS:
  case CIRCUIT_CCCS:
  case CIRCUIT_CCVS:
    return 4u;
  default:
    return 0u;
  }
}

static bool post_find_component(const CopperTopology *topology,
                                const char *reference, size_t *out_index) {
  if (topology == NULL || reference == NULL || out_index == NULL)
    return false;
  for (size_t i = 0u; i < topology->component_count; ++i) {
    if (topology->components[i].reference != NULL &&
        strcmp(topology->components[i].reference, reference) == 0) {
      *out_index = i;
      return true;
    }
  }
  return false;
}

static bool post_find_component_terminal(
    const CopperTopology *topology, size_t component_index,
    const char *pin_number, size_t *out_terminal_index) {
  if (topology == NULL || pin_number == NULL || out_terminal_index == NULL ||
      component_index >= topology->component_count)
    return false;
  const CopperTopologyComponent *component =
      &topology->components[component_index];
  if ((size_t)component->first_terminal > topology->terminal_count ||
      (size_t)component->terminal_count >
          topology->terminal_count - (size_t)component->first_terminal)
    return false;
  for (size_t i = 0u; i < component->terminal_count; ++i) {
    size_t index = (size_t)component->first_terminal + i;
    const CopperTopologyTerminal *terminal = &topology->terminals[index];
    if (terminal->number != NULL &&
        strcmp(terminal->number, pin_number) == 0) {
      *out_terminal_index = index;
      return true;
    }
  }
  return false;
}

void copper_pcb_post_layout_options_init(CopperPcbPostLayoutOptions *options) {
  if (options == NULL)
    return;
  memset(options, 0, sizeof(*options));
  options->max_contacts = 250000u;
  options->max_nodes = 100000u;
  options->max_branches = 200000u;
  copper_pcb_physics_config_init(&options->physics);
  options->mna = mna_default_options();
}

static CopperPcbPostLayoutStatus post_map_terminals(
    Arena *arena, const Board *board, const CopperTopology *topology,
    const EngineeringComponentBinding *bindings, size_t binding_count,
    const CopperPcbNetwork *network, const uint32_t *logical_net_nodes,
    size_t logical_net_node_count, uint32_t **out_terminal_nodes,
    uint32_t **out_terminal_pads, size_t *out_mapped_count,
    CopperPcbPostLayoutResult *out) {
  if (topology->terminal_count > SIZE_MAX / sizeof(uint32_t))
    return COPPER_PCB_POST_LAYOUT_ERR_MEMORY;
  uint32_t *terminal_nodes = topology->terminal_count != 0u
      ? (uint32_t *)arena_alloc_array(arena, sizeof(*terminal_nodes),
                                      topology->terminal_count)
      : NULL;
  uint32_t *terminal_pads = topology->terminal_count != 0u
      ? (uint32_t *)arena_alloc_array(arena, sizeof(*terminal_pads),
                                      topology->terminal_count)
      : NULL;
  if (topology->terminal_count != 0u &&
      (terminal_nodes == NULL || terminal_pads == NULL))
    return COPPER_PCB_POST_LAYOUT_ERR_MEMORY;
  for (size_t i = 0u; i < topology->terminal_count; ++i) {
    terminal_nodes[i] = UINT32_MAX;
    terminal_pads[i] = UINT32_MAX;
  }

  size_t mapped = 0u;
  for (size_t ci = 0u; ci < topology->component_count; ++ci) {
    const CopperTopologyComponent *component = &topology->components[ci];
    size_t footprint_index = SIZE_MAX;
    const BoardFootprint *footprint = post_find_footprint(
        board, component->reference, &footprint_index);
    const EngineeringComponentBinding *binding = post_binding_find(
        bindings, binding_count, component->reference);
    if (footprint == NULL || footprint_index > UINT32_MAX) {
      out->unmapped_terminal_count += component->terminal_count;
      continue;
    }
    if ((size_t)component->first_terminal > topology->terminal_count ||
        (size_t)component->terminal_count >
            topology->terminal_count - (size_t)component->first_terminal)
      return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;

    for (size_t pi = 0u; pi < component->terminal_count; ++pi) {
      size_t terminal_index = (size_t)component->first_terminal + pi;
      const CopperTopologyTerminal *terminal =
          &topology->terminals[terminal_index];
      if (terminal->no_connect ||
          terminal->net_index == COPPER_TOPOLOGY_NO_NET)
        continue;
      if (terminal->net_index >= topology->net_count ||
          terminal->net_index >= logical_net_node_count ||
          logical_net_nodes == NULL)
        return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;

      const char *pad_number = post_terminal_pad_number(terminal, binding);
      uint32_t pad_index = UINT32_MAX;
      const BoardPad *pad = pad_number != NULL
          ? post_find_pad(board, footprint_index, pad_number, &pad_index)
          : NULL;
      if (pad == NULL || pad->net == 0u) {
        ++out->unmapped_terminal_count;
        continue;
      }
      const BoardNet *physical_net = post_find_net(board, pad->net);
      const char *logical_net = topology->nets[terminal->net_index].name;
      if (physical_net == NULL || physical_net->name == NULL ||
          logical_net == NULL || strcmp(physical_net->name, logical_net) != 0) {
        ++out->unmapped_terminal_count;
        continue;
      }
      uint32_t network_node = UINT32_MAX;
      if (!post_find_network_node(network, pad, pad->net, &network_node)) {
        ++out->unmapped_terminal_count;
        continue;
      }
      terminal_nodes[terminal_index] = network_node;
      terminal_pads[terminal_index] = pad_index;
      ++mapped;
    }
  }
  if (mapped == 0u || out->unmapped_terminal_count != 0u) {
    *out_terminal_nodes = terminal_nodes;
    *out_terminal_pads = terminal_pads;
    *out_mapped_count = mapped;
    out->message = "One or more connected logical terminals could not be mapped through an explicit footprint pad to the physical copper network.";
    return COPPER_PCB_POST_LAYOUT_PARTIAL;
  }
  *out_terminal_nodes = terminal_nodes;
  *out_terminal_pads = terminal_pads;
  *out_mapped_count = mapped;
  return COPPER_PCB_POST_LAYOUT_OK;
}

CopperPcbPostLayoutStatus copper_pcb_post_layout_solve(
    Arena *arena, const Board *board, const CopperTopology *topology,
    const struct EngineeringComponentBinding *bindings, size_t binding_count,
    const Circuit *logical_circuit,
    const MnaOperatingPoint *logical_operating_point,
    const uint32_t *logical_net_nodes, size_t logical_net_node_count,
    const CopperPcbPostLayoutOptions *options,
    CopperPcbPostLayoutResult *out) {
  if (out != NULL)
    memset(out, 0, sizeof(*out));
  if (arena == NULL || board == NULL || topology == NULL || bindings == NULL ||
      logical_circuit == NULL || logical_operating_point == NULL ||
      logical_net_nodes == NULL || options == NULL || out == NULL ||
      (binding_count != 0u && bindings == NULL) ||
      !logical_operating_point->converged ||
      logical_net_node_count != topology->net_count ||
      options->max_contacts == 0u || options->max_nodes == 0u ||
      options->max_branches == 0u)
    return COPPER_PCB_POST_LAYOUT_ERR_ARGUMENT;
  if ((topology->component_count != 0u && topology->components == NULL) ||
      (topology->terminal_count != 0u && topology->terminals == NULL) ||
      (topology->net_count != 0u && topology->nets == NULL) ||
      (logical_circuit->element_count != 0u && logical_circuit->elements == NULL))
    return COPPER_PCB_POST_LAYOUT_ERR_ARGUMENT;

  CopperConnectivityGraph *graph = (CopperConnectivityGraph *)arena_alloc(
      arena, sizeof(*graph));
  if (graph == NULL)
    return COPPER_PCB_POST_LAYOUT_ERR_MEMORY;
  memset(graph, 0, sizeof(*graph));
  CopperConnectivityStatus connectivity_status =
      copper_connectivity_analyze_with_graph(
          board, NULL, arena, NULL, &out->connectivity, options->max_contacts,
          graph);
  if (connectivity_status != COPPER_CONNECTIVITY_OK) {
    out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
    out->message = "Board connectivity graph is incomplete or exceeded its capacity.";
    return out->status;
  }

  CopperPcbNetworkOptions network_options;
  memset(&network_options, 0, sizeof(network_options));
  network_options.max_nodes = options->max_nodes;
  network_options.max_branches = options->max_branches;
  network_options.require_complete_contact_graph = true;
  network_options.physics = options->physics;
  CopperPcbNetworkStatus network_status = copper_pcb_network_build(
      board, graph, &network_options, arena, &out->network);
  out->network_coverage = out->network.coverage;
  out->branch_count = out->network.branch_count;
  if (network_status != PCB_NETWORK_OK || !out->network.complete) {
    out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
    out->message = "The physical copper network contains unsupported geometry or missing electrical parameters; post-layout MNA was not run.";
    return out->status;
  }

  uint32_t *terminal_nodes = NULL;
  uint32_t *terminal_pads = NULL;
  size_t mapped_terminal_count = 0u;
  CopperPcbPostLayoutStatus mapping_status = post_map_terminals(
      arena, board, topology, bindings, binding_count, &out->network,
      logical_net_nodes, logical_net_node_count, &terminal_nodes,
      &terminal_pads, &mapped_terminal_count, out);
  if (mapping_status != COPPER_PCB_POST_LAYOUT_OK) {
    out->status = mapping_status;
    return out->status;
  }

  if (out->network.node_count == 0u ||
      out->network.node_count > UINT32_MAX ||
      out->network.branch_count > SIZE_MAX / sizeof(uint32_t))
    return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;

  uint32_t *parents = (uint32_t *)arena_alloc_array(
      arena, sizeof(*parents), out->network.node_count);
  bool *root_has_terminal = (bool *)arena_alloc_array(
      arena, sizeof(*root_has_terminal), out->network.node_count);
  if (parents == NULL || root_has_terminal == NULL)
    return COPPER_PCB_POST_LAYOUT_ERR_MEMORY;
  for (size_t i = 0u; i < out->network.node_count; ++i) {
    if (i > UINT32_MAX)
      return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;
    parents[i] = (uint32_t)i;
    root_has_terminal[i] = false;
  }
  for (size_t i = 0u; i < out->network.branch_count; ++i) {
    const CopperPcbNetworkBranch *branch = &out->network.branches[i];
    if (branch->node_a >= out->network.node_count ||
        branch->node_b >= out->network.node_count || !branch->has_resistance ||
        branch->resistance_upper_pico_ohm == 0u ||
        branch->resistance_upper_pico_ohm <
            branch->resistance_lower_pico_ohm) {
      out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
      out->message = "A physical copper branch has no valid resistance interval.";
      return out->status;
    }
    (void)post_union(parents, branch->node_a, branch->node_b);
  }
  for (size_t i = 0u; i < topology->terminal_count; ++i) {
    if (terminal_nodes[i] != UINT32_MAX) {
      uint32_t root = post_root(parents, terminal_nodes[i]);
      root_has_terminal[root] = true;
    }
  }
  for (size_t ni = 0u; ni < topology->net_count; ++ni) {
    uint32_t expected_root = UINT32_MAX;
    bool net_disconnected = false;
    for (size_t ci = 0u; ci < topology->component_count &&
                         !net_disconnected; ++ci) {
      const CopperTopologyComponent *component = &topology->components[ci];
      for (size_t pi = 0u; pi < component->terminal_count; ++pi) {
        size_t ti = (size_t)component->first_terminal + pi;
        const CopperTopologyTerminal *terminal = &topology->terminals[ti];
        if (terminal->net_index != ni || terminal_nodes[ti] == UINT32_MAX)
          continue;
        uint32_t root = post_root(parents, terminal_nodes[ti]);
        if (expected_root == UINT32_MAX)
          expected_root = root;
        else if (root != expected_root) {
          net_disconnected = true;
          break;
        }
      }
    }
    if (net_disconnected)
      ++out->disconnected_net_count;
  }
  if (out->disconnected_net_count != 0u) {
    out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
    out->message = "At least one logical net has multiple physically disconnected copper components; post-layout MNA was not run.";
    return out->status;
  }

  for (size_t i = 0u; i < out->network.node_count; ++i) {
    if (post_root(parents, (uint32_t)i) == i && !root_has_terminal[i])
      ++out->orphan_copper_component_count;
  }

  uint32_t ground_network_node = UINT32_MAX;
  for (size_t ci = 0u; ci < topology->component_count &&
                       ground_network_node == UINT32_MAX; ++ci) {
    const CopperTopologyComponent *component = &topology->components[ci];
    for (size_t pi = 0u; pi < component->terminal_count; ++pi) {
      size_t ti = (size_t)component->first_terminal + pi;
      const CopperTopologyTerminal *terminal = &topology->terminals[ti];
      if (terminal->net_index != COPPER_TOPOLOGY_NO_NET &&
          terminal->net_index < logical_net_node_count &&
          logical_net_nodes[terminal->net_index] == 0u &&
          terminal_nodes[ti] != UINT32_MAX) {
        ground_network_node = terminal_nodes[ti];
        break;
      }
    }
  }
  if (ground_network_node == UINT32_MAX) {
    out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
    out->message = "No physical component terminal maps to the logical circuit reference node; a ground reference will not be invented.";
    return out->status;
  }

  uint32_t *node_map = (uint32_t *)arena_alloc_array(
      arena, sizeof(*node_map), out->network.node_count);
  if (node_map == NULL)
    return COPPER_PCB_POST_LAYOUT_ERR_MEMORY;
  for (size_t i = 0u; i < out->network.node_count; ++i)
    node_map[i] = UINT32_MAX;
  size_t kept_node_count = 0u;
  for (size_t i = 0u; i < out->network.node_count; ++i) {
    uint32_t root = post_root(parents, (uint32_t)i);
    if (!root_has_terminal[root])
      continue;
    if ((uint32_t)i == ground_network_node)
      node_map[i] = 0u;
    else {
      if (kept_node_count >= UINT32_MAX)
        return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;
      node_map[i] = (uint32_t)(++kept_node_count);
    }
  }
  if (kept_node_count == 0u || kept_node_count > UINT32_MAX)
    return COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT;

  size_t included_branch_count = 0u;
  for (size_t i = 0u; i < out->network.branch_count; ++i) {
    const CopperPcbNetworkBranch *branch = &out->network.branches[i];
    uint32_t root = post_root(parents, branch->node_a);
    if (root_has_terminal[root])
      ++included_branch_count;
  }
  if (logical_circuit->element_count > SIZE_MAX - included_branch_count)
    return COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT;
  CircuitStatus circuit_status = circuit_init(
      arena, &out->circuit, (uint32_t)kept_node_count,
      logical_circuit->element_count + included_branch_count);
  if (circuit_status != CIRCUIT_OK)
    return COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT;

  /* Preserve logical element order so dependent-source control_element_index
   * values remain valid. Only the terminal node IDs are replaced. */
  for (size_t ei = 0u; ei < logical_circuit->element_count; ++ei) {
    const CircuitElement *logical_element = &logical_circuit->elements[ei];
    size_t required = post_element_pin_count(logical_element->kind);
    size_t component_index = SIZE_MAX;
    if (required == 0u || logical_element->reference == NULL ||
        !post_find_component(topology, logical_element->reference,
                             &component_index)) {
      out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
      out->message = "A logical circuit element has no matching topology component or supported terminal count.";
      return out->status;
    }
    const EngineeringComponentBinding *binding = post_binding_find(
        bindings, binding_count, logical_element->reference);
    if (binding == NULL || binding->physical_only ||
        binding->pin_count != required) {
      out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
      out->message = "A simulated component has no complete explicit model-pin to footprint-pad mapping.";
      return out->status;
    }
    CircuitElement element = *logical_element;
    uint32_t mapped_nodes[4] = {0u, 0u, 0u, 0u};
    const uint32_t logical_nodes[4] = {
        logical_element->n1, logical_element->n2,
        logical_element->n3, logical_element->n4};
    for (size_t pi = 0u; pi < required; ++pi) {
      size_t terminal_index = SIZE_MAX;
      if (binding->pin_numbers[pi] == NULL ||
          !post_find_component_terminal(topology, component_index,
                                        binding->pin_numbers[pi],
                                        &terminal_index) ||
          terminal_nodes[terminal_index] == UINT32_MAX ||
          terminal_index >= topology->terminal_count) {
        out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
        out->message = "A simulated model pin does not resolve to a connected physical pad.";
        return out->status;
      }
      const CopperTopologyTerminal *terminal =
          &topology->terminals[terminal_index];
      if (terminal->net_index >= logical_net_node_count ||
          logical_net_nodes[terminal->net_index] != logical_nodes[pi] ||
          node_map[terminal_nodes[terminal_index]] == UINT32_MAX) {
        out->status = COPPER_PCB_POST_LAYOUT_PARTIAL;
        out->message = "Logical model terminal order disagrees with topology or physical network mapping.";
        return out->status;
      }
      mapped_nodes[pi] = node_map[terminal_nodes[terminal_index]];
    }
    element.n1 = mapped_nodes[0];
    element.n2 = mapped_nodes[1];
    if (required >= 3u) element.n3 = mapped_nodes[2];
    if (required >= 4u) element.n4 = mapped_nodes[3];
    circuit_status = circuit_add(&out->circuit, &element);
    if (circuit_status != CIRCUIT_OK)
      return COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT;
  }

  out->branch_element_indices = out->network.branch_count != 0u
      ? (size_t *)arena_alloc_array(arena, sizeof(*out->branch_element_indices),
                                    out->network.branch_count)
      : NULL;
  if (out->network.branch_count != 0u &&
      out->branch_element_indices == NULL)
    return COPPER_PCB_POST_LAYOUT_ERR_MEMORY;
  for (size_t bi = 0u; bi < out->network.branch_count; ++bi) {
    out->branch_element_indices[bi] = SIZE_MAX;
    const CopperPcbNetworkBranch *branch = &out->network.branches[bi];
    uint32_t root = post_root(parents, branch->node_a);
    if (!root_has_terminal[root])
      continue;
    double resistance_ohm = 0.0;
    if (!copper_pcb_physics_pico_ohm_to_ohm(
            branch->resistance_upper_pico_ohm, &resistance_ohm) ||
        !isfinite(resistance_ohm) || resistance_ohm <= 0.0 ||
        node_map[branch->node_a] == UINT32_MAX ||
        node_map[branch->node_b] == UINT32_MAX)
      return COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT;
    char reference[48];
    (void)snprintf(reference, sizeof(reference), "__COPPER_PCB_R%08lu",
                   (unsigned long)bi);
    char *reference_copy = (char *)arena_alloc(arena, strlen(reference) + 1u);
    if (reference_copy == NULL)
      return COPPER_PCB_POST_LAYOUT_ERR_MEMORY;
    memcpy(reference_copy, reference, strlen(reference) + 1u);
    CircuitElement copper_element;
    memset(&copper_element, 0, sizeof(copper_element));
    copper_element.kind = CIRCUIT_RESISTOR;
    copper_element.reference = reference_copy;
    copper_element.n1 = node_map[branch->node_a];
    copper_element.n2 = node_map[branch->node_b];
    copper_element.value_si = resistance_ohm;
    circuit_status = circuit_add(&out->circuit, &copper_element);
    if (circuit_status != CIRCUIT_OK)
      return COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT;
    out->branch_element_indices[bi] = out->circuit.element_count - 1u;
    ++out->simulated_branch_count;
  }
  out->branch_count = out->network.branch_count;
  if (circuit_validate(&out->circuit) != CIRCUIT_OK)
    return COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT;

  out->terminals = topology->terminal_count != 0u
      ? (CopperPcbPostLayoutTerminal *)arena_alloc_array(
            arena, sizeof(*out->terminals), topology->terminal_count)
      : NULL;
  if (topology->terminal_count != 0u && out->terminals == NULL)
    return COPPER_PCB_POST_LAYOUT_ERR_MEMORY;
  for (size_t ci = 0u; ci < topology->component_count; ++ci) {
    const CopperTopologyComponent *component = &topology->components[ci];
    for (size_t pi = 0u; pi < component->terminal_count; ++pi) {
      size_t ti = (size_t)component->first_terminal + pi;
      const CopperTopologyTerminal *terminal = &topology->terminals[ti];
      if (terminal_nodes[ti] == UINT32_MAX || terminal->net_index >= topology->net_count)
        continue;
      uint32_t circuit_node = node_map[terminal_nodes[ti]];
      if (circuit_node >= out->operating_point.node_voltage_count &&
          out->operating_point.node_voltage_count != 0u)
        return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;
      CopperPcbPostLayoutTerminal *item =
          &out->terminals[out->terminal_count++];
      item->reference = component->reference;
      item->pin = terminal->number;
      item->net_name = topology->nets[terminal->net_index].name;
      item->footprint_pad = terminal_pads[ti] < board->pad_count
          ? board->pads[terminal_pads[ti]].number : terminal->footprint_pad;
      item->board_pad_index = terminal_pads[ti];
      item->network_node_id = terminal_nodes[ti];
    }
  }

  MnaOptions mna_options = options->mna;
  /* The pre-layout initial-voltage vector has a different node ordering. */
  mna_options.initial_node_voltages_v = NULL;
  mna_options.initial_node_mask = NULL;
  mna_options.initial_node_voltage_count = 0u;
  CopperElectricalAnalysisRequest analysis_request =
      copper_electrical_analysis_dc_request(&mna_options);
  CopperElectricalAnalysisStatus analysis_status = copper_electrical_analyze(
      arena, &out->circuit, &analysis_request, &out->electrical_analysis);
  if (analysis_status != COPPER_ELECTRICAL_ANALYSIS_OK ||
      !out->electrical_analysis.converged) {
    out->status = COPPER_PCB_POST_LAYOUT_ERR_SIMULATION;
    out->message = mna_status_name(out->electrical_analysis.solver_status);
    return out->status;
  }
  out->operating_point = out->electrical_analysis.result.dc;
  out->converged = true;
  out->used_upper_resistance_bounds = true;

  for (size_t i = 0u; i < out->terminal_count; ++i) {
    CopperPcbPostLayoutTerminal *terminal = &out->terminals[i];
    size_t topology_terminal_index = SIZE_MAX;
    size_t component_index = SIZE_MAX;
    if (!post_find_component(topology, terminal->reference, &component_index) ||
        !post_find_component_terminal(topology, component_index, terminal->pin,
                                      &topology_terminal_index))
      return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;
    const CopperTopologyTerminal *logical_terminal =
        &topology->terminals[topology_terminal_index];
    uint32_t logical_node = logical_net_nodes[logical_terminal->net_index];
    uint32_t circuit_node = node_map[terminal->network_node_id];
    if (logical_node >= logical_operating_point->node_voltage_count ||
        circuit_node >= out->operating_point.node_voltage_count)
      return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;
    terminal->schematic_voltage_v =
        logical_operating_point->node_voltages_v[logical_node];
    terminal->post_layout_voltage_v =
        out->operating_point.node_voltages_v[circuit_node];
    double delta = terminal->post_layout_voltage_v -
                   terminal->schematic_voltage_v;
    terminal->absolute_voltage_delta_v = delta < 0.0 ? -delta : delta;
    if (!out->has_terminal_voltage_delta ||
        terminal->absolute_voltage_delta_v >
            out->maximum_terminal_voltage_delta_v)
      out->maximum_terminal_voltage_delta_v =
          terminal->absolute_voltage_delta_v;
    out->has_terminal_voltage_delta = true;
  }

  for (size_t bi = 0u; bi < out->branch_count; ++bi) {
    size_t element_index = out->branch_element_indices[bi];
    if (element_index == SIZE_MAX)
      continue;
    if (element_index >= out->operating_point.element_current_count)
      return COPPER_PCB_POST_LAYOUT_ERR_MAPPING;
    double current = out->operating_point.element_currents_a[element_index];
    double resistance = out->circuit.elements[element_index].value_si;
    out->total_copper_loss_w += current * current * resistance;
  }
  if (!isfinite(out->total_copper_loss_w))
    return COPPER_PCB_POST_LAYOUT_ERR_SIMULATION;

  out->status = out->orphan_copper_component_count == 0u
      ? COPPER_PCB_POST_LAYOUT_OK : COPPER_PCB_POST_LAYOUT_PARTIAL;
  out->message = out->status == COPPER_PCB_POST_LAYOUT_OK
      ? "Post-layout DC MNA converged using the complete supported physical copper network."
      : "Post-layout DC MNA converged, but one or more orphan copper components were excluded from the circuit model.";
  return out->status;
}

const char *copper_pcb_post_layout_status_name(
    CopperPcbPostLayoutStatus status) {
  switch (status) {
  case COPPER_PCB_POST_LAYOUT_OK: return "OK";
  case COPPER_PCB_POST_LAYOUT_PARTIAL: return "PARTIAL";
  case COPPER_PCB_POST_LAYOUT_ERR_ARGUMENT: return "ERR_ARGUMENT";
  case COPPER_PCB_POST_LAYOUT_ERR_MEMORY: return "ERR_MEMORY";
  case COPPER_PCB_POST_LAYOUT_ERR_CONNECTIVITY: return "ERR_CONNECTIVITY";
  case COPPER_PCB_POST_LAYOUT_ERR_NETWORK: return "ERR_NETWORK";
  case COPPER_PCB_POST_LAYOUT_ERR_MAPPING: return "ERR_MAPPING";
  case COPPER_PCB_POST_LAYOUT_ERR_OPEN_NET: return "ERR_OPEN_NET";
  case COPPER_PCB_POST_LAYOUT_ERR_CIRCUIT: return "ERR_CIRCUIT";
  case COPPER_PCB_POST_LAYOUT_ERR_SIMULATION: return "ERR_SIMULATION";
  default: return "UNKNOWN_STATUS";
  }
}
