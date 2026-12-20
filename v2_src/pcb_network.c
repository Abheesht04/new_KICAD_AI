#include "pcb_network.h"
#include "g2_contact.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static bool network_same_point(G2Point a, G2Point b) {
  return a.x == b.x && a.y == b.y;
}

static void network_sat_inc(size_t *value) {
  if (value && *value < SIZE_MAX)
    ++*value;
}

static bool network_layer_in_mask(BoardLayerMask mask, BoardLayer layer) {
  return (unsigned)layer < (unsigned)BOARD_LAYER_COUNT &&
         board_layer_is_copper(layer) &&
         (mask & BOARD_LAYER_BIT(layer)) != 0u;
}

static CopperPcbNetworkStatus network_get_node(
    CopperPcbNetwork *network, uint32_t net_id, BoardLayer layer,
    G2Point position, CopperPcbNetworkNodeKind kind, bool is_terminal,
    CopperBoardObjectRef source, uint32_t *out_id) {
  if (!network || !out_id || net_id == 0u || !board_layer_is_copper(layer))
    return PCB_NETWORK_ERR_ARGUMENT;
  for (size_t i = 0u; i < network->node_count; ++i) {
    CopperPcbNetworkNode *node = &network->nodes[i];
    if (node->net_id == net_id && node->layer == layer &&
        network_same_point(node->position, position)) {
      network_sat_inc(&node->merged_object_count);
      node->is_terminal = node->is_terminal || is_terminal;
      node->is_junction = node->is_junction ||
                          kind == PCB_NETWORK_NODE_JUNCTION;
      if (node->is_terminal)
        node->kind = PCB_NETWORK_NODE_PAD_TERMINAL;
      else if (node->is_junction)
        node->kind = PCB_NETWORK_NODE_JUNCTION;
      *out_id = node->node_id;
      return PCB_NETWORK_OK;
    }
  }
  if (network->node_count >= network->node_capacity ||
      network->node_count > UINT32_MAX)
    return PCB_NETWORK_ERR_CAPACITY;
  size_t index = network->node_count++;
  CopperPcbNetworkNode *node = &network->nodes[index];
  memset(node, 0, sizeof(*node));
  node->node_id = (uint32_t)index;
  node->net_id = net_id;
  node->layer = layer;
  node->position = position;
  node->has_exact_position = true;
  node->kind = kind;
  node->source_object = source;
  node->is_terminal = is_terminal;
  node->is_junction = kind == PCB_NETWORK_NODE_JUNCTION;
  node->merged_object_count = 1u;
  *out_id = node->node_id;
  return PCB_NETWORK_OK;
}

static CopperPcbNetworkStatus network_add_branch(
    CopperPcbNetwork *network, uint32_t node_a, uint32_t node_b,
    uint32_t net_id, BoardLayer layer, BoardLayerMask layer_mask,
    CopperPcbNetworkBranchKind kind, CopperBoardObjectRef source) {
  if (!network || node_a >= network->node_count ||
      node_b >= network->node_count || node_a == node_b || net_id == 0u)
    return PCB_NETWORK_ERR_ARGUMENT;
  if (network->branch_count >= network->branch_capacity ||
      network->branch_count > UINT32_MAX)
    return PCB_NETWORK_ERR_CAPACITY;
  CopperPcbNetworkBranch *branch =
      &network->branches[network->branch_count];
  memset(branch, 0, sizeof(*branch));
  branch->branch_id = (uint32_t)network->branch_count;
  branch->node_a = node_a;
  branch->node_b = node_b;
  branch->net_id = net_id;
  branch->layer = layer;
  branch->layer_mask = layer_mask;
  branch->kind = kind;
  branch->source_object = source;
  branch->geometry_exact = true;
  network_sat_inc(&network->nodes[node_a].incident_branch_count);
  network_sat_inc(&network->nodes[node_b].incident_branch_count);
  ++network->branch_count;
  return PCB_NETWORK_OK;
}

static bool network_is_two_layer_outer_stack(const Board *board) {
  size_t copper_layers = 0u;
  bool front = false, back = false;
  if (board == NULL || board->rules.copper_layers != 2u ||
      board->layers == NULL)
    return false;
  for (size_t i = 0u; i < board->layer_count; ++i) {
    if (!board_layer_is_copper(board->layers[i].id))
      continue;
    ++copper_layers;
    front = front || board->layers[i].id == BOARD_LAYER_F_CU;
    back = back || board->layers[i].id == BOARD_LAYER_B_CU;
  }
  return copper_layers == 2u && front && back;
}

static CopperPcbNetworkStatus network_add_pad_terminals(
    const Board *board, const CopperPcbNetworkOptions *options,
    CopperPcbNetwork *network) {
  for (size_t pi = 0u; pi < board->pad_count; ++pi) {
    const BoardPad *pad = &board->pads[pi];
    if (pad->net == 0u)
      continue;

    /* This first network extractor models standard pads only. */
    if (pad->shape == BOARD_PAD_CUSTOM || pad->custom_primitive_count != 0u ||
        pad->type == BOARD_PAD_CONNECT) {
      network->topology_complete = false;
      network->exact_junctions_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
    }
    if (pad->type == BOARD_PAD_NPTH) {
      network->topology_complete = false;
      network->exact_junctions_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
      continue;
    }

    CopperBoardObjectRef source = copper_board_ref_pad(board, (uint32_t)pi);
    size_t layers_added = 0u;
    uint32_t previous_node = UINT32_MAX;
    BoardLayer previous_layer = BOARD_LAYER_F_CU;
    for (unsigned li = 0u; li < (unsigned)BOARD_LAYER_COUNT; ++li) {
      BoardLayer layer = (BoardLayer)li;
      if (!network_layer_in_mask(pad->layers, layer))
        continue;

      uint32_t node_id = 0u;
      CopperPcbNetworkStatus status = network_get_node(
          network, pad->net, layer, pad->pos,
          PCB_NETWORK_NODE_PAD_TERMINAL, true, source, &node_id);
      if (status != PCB_NETWORK_OK)
        return status;

      if (layers_added != 0u) {
        bool drill_center_exact = pad->drill_offset.x == 0 &&
                                  pad->drill_offset.y == 0;
        bool valid_through_geometry =
            pad->type == BOARD_PAD_THRU && drill_center_exact &&
            pad->drill.x > 0 && pad->drill.y > 0;
        if (!valid_through_geometry) {
          network->topology_complete = false;
          network->exact_junctions_complete = false;
          network->electrical_parameters_complete = false;
          network_sat_inc(&network->unsupported_geometry_count);
          network_sat_inc(&network->unsupported_branch_count);
        } else {
          BoardLayerMask span = BOARD_LAYER_BIT(previous_layer) |
                                BOARD_LAYER_BIT(layer);
          status = network_add_branch(
              network, previous_node, node_id, pad->net, previous_layer,
              span, PCB_NETWORK_BRANCH_PAD_PLATING, source);
          if (status != PCB_NETWORK_OK)
            return status;
          CopperPcbNetworkBranch *branch =
              &network->branches[network->branch_count - 1u];
          bool supported_two_layer_barrel =
              previous_layer == BOARD_LAYER_F_CU &&
              layer == BOARD_LAYER_B_CU && layers_added == 1u &&
              network_is_two_layer_outer_stack(board) &&
              board->rules.board_thickness > 0 &&
              options->physics.barrel_plating_thickness_nm > 0;
          uint64_t inner_diameter_nm =
              (uint64_t)(pad->drill.x < pad->drill.y ? pad->drill.x : pad->drill.y);
          uint64_t resistance_upper = 0u;
          CopperPcbPhysicsStatus physics_status = COPPER_PCB_PHYSICS_ERR_RANGE;
          if (supported_two_layer_barrel) {
            physics_status = copper_pcb_barrel_resistance_upper(
                (uint64_t)board->rules.board_thickness, inner_diameter_nm,
                (uint64_t)options->physics.barrel_plating_thickness_nm,
                &options->physics.material,
                options->physics.temperature_milli_c, &resistance_upper);
          }
          if (physics_status != COPPER_PCB_PHYSICS_OK || resistance_upper == 0u) {
            network->electrical_parameters_complete = false;
            network_sat_inc(&network->unsupported_branch_count);
          } else {
            branch->length_lower_nm = (uint64_t)board->rules.board_thickness;
            branch->length_upper_nm = (uint64_t)board->rules.board_thickness;
            branch->width_nm = inner_diameter_nm;
            branch->thickness_nm =
                (uint64_t)options->physics.barrel_plating_thickness_nm;
            branch->resistance_lower_pico_ohm = 0u;
            branch->resistance_upper_pico_ohm = resistance_upper;
            branch->has_resistance = true;
          }
        }
      }

      previous_node = node_id;
      previous_layer = layer;
      ++layers_added;
    }

    if (layers_added == 0u ||
        (pad->type == BOARD_PAD_THRU &&
         (layers_added < 2u || pad->drill.x <= 0 || pad->drill.y <= 0 ||
          pad->drill_offset.x != 0 || pad->drill_offset.y != 0))) {
      network->topology_complete = false;
      network->exact_junctions_complete = false;
      network->electrical_parameters_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
    } else if (pad->type == BOARD_PAD_THRU &&
               (layers_added != 2u || !network_is_two_layer_outer_stack(board) ||
                board->rules.board_thickness <= 0 ||
                options->physics.barrel_plating_thickness_nm <= 0)) {
      /* Copper layers are electrically linked, but the physical barrel path
       * is not numerically characterized without the simple two-layer stack
       * and explicit board/plating dimensions. */
      network->electrical_parameters_complete = false;
      network_sat_inc(&network->unsupported_branch_count);
    }
  }
  return PCB_NETWORK_OK;
}

static CopperPcbNetworkStatus network_add_via_transitions(
    const Board *board, const CopperPcbNetworkOptions *options,
    CopperPcbNetwork *network) {
  for (size_t vi = 0u; vi < board->via_count; ++vi) {
    const BoardVia *via = &board->vias[vi];
    if (via->net == 0u)
      continue;

    if (!via->plated || via->type == BOARD_VIA_UNKNOWN || via->drill <= 0 ||
        via->size <= via->drill || !board_layer_is_copper(via->from) ||
        !board_layer_is_copper(via->to)) {
      network->topology_complete = false;
      network->exact_junctions_complete = false;
      network->electrical_parameters_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
      network_sat_inc(&network->unsupported_branch_count);
      continue;
    }

    CopperBoardObjectRef source = copper_board_ref_via(board, (uint32_t)vi);
    bool outer_through_span =
        (via->from == BOARD_LAYER_F_CU && via->to == BOARD_LAYER_B_CU) ||
        (via->from == BOARD_LAYER_B_CU && via->to == BOARD_LAYER_F_CU);

    /* The first fully parameterized barrel case is a conventional two-layer
     * through via. Do not walk every possible enum layer: inactive KiCad inner
     * layers are not physical layers in a two-layer board. */
    if (via->type == BOARD_VIA_THROUGH && outer_through_span &&
        network_is_two_layer_outer_stack(board)) {
      uint32_t front_node = UINT32_MAX;
      uint32_t back_node = UINT32_MAX;
      CopperPcbNetworkStatus status = network_get_node(
          network, via->net, BOARD_LAYER_F_CU, via->pos,
          PCB_NETWORK_NODE_VIA_LAND, false, source, &front_node);
      if (status != PCB_NETWORK_OK)
        return status;
      status = network_get_node(
          network, via->net, BOARD_LAYER_B_CU, via->pos,
          PCB_NETWORK_NODE_VIA_LAND, false, source, &back_node);
      if (status != PCB_NETWORK_OK)
        return status;
      status = network_add_branch(
          network, front_node, back_node, via->net, BOARD_LAYER_F_CU,
          BOARD_LAYER_BIT(BOARD_LAYER_F_CU) |
              BOARD_LAYER_BIT(BOARD_LAYER_B_CU),
          PCB_NETWORK_BRANCH_VIA_BARREL, source);
      if (status != PCB_NETWORK_OK)
        return status;
      CopperPcbNetworkBranch *branch =
          &network->branches[network->branch_count - 1u];
      uint64_t resistance_upper = 0u;
      CopperPcbPhysicsStatus physics_status = COPPER_PCB_PHYSICS_ERR_RANGE;
      if (board->rules.board_thickness > 0 &&
          options->physics.barrel_plating_thickness_nm > 0) {
        physics_status = copper_pcb_barrel_resistance_upper(
            (uint64_t)board->rules.board_thickness, (uint64_t)via->drill,
            (uint64_t)options->physics.barrel_plating_thickness_nm,
            &options->physics.material,
            options->physics.temperature_milli_c, &resistance_upper);
      }
      if (physics_status != COPPER_PCB_PHYSICS_OK || resistance_upper == 0u) {
        network->electrical_parameters_complete = false;
        network_sat_inc(&network->unsupported_branch_count);
      } else {
        branch->length_lower_nm = (uint64_t)board->rules.board_thickness;
        branch->length_upper_nm = (uint64_t)board->rules.board_thickness;
        branch->width_nm = (uint64_t)via->drill;
        branch->thickness_nm =
            (uint64_t)options->physics.barrel_plating_thickness_nm;
        branch->resistance_lower_pico_ohm = 0u;
        branch->resistance_upper_pico_ohm = resistance_upper;
        branch->has_resistance = true;
      }
      continue;
    }

    /* Preserve a coarse layer-connectivity representation for other via
     * spans, but never mark it electrically complete without explicit layer
     * depths and a supported barrel model. */
    unsigned lo = (unsigned)(via->from < via->to ? via->from : via->to);
    unsigned hi = (unsigned)(via->from > via->to ? via->from : via->to);
    uint32_t previous_node = UINT32_MAX;
    BoardLayer previous_layer = BOARD_LAYER_F_CU;
    size_t layer_count = 0u;
    for (unsigned li = lo; li <= hi; ++li) {
      BoardLayer layer = (BoardLayer)li;
      if (!board_layer_is_copper(layer))
        continue;
      uint32_t node_id = 0u;
      CopperPcbNetworkStatus status = network_get_node(
          network, via->net, layer, via->pos,
          PCB_NETWORK_NODE_VIA_LAND, false, source, &node_id);
      if (status != PCB_NETWORK_OK)
        return status;
      if (layer_count != 0u) {
        BoardLayerMask span = BOARD_LAYER_BIT(previous_layer) |
                              BOARD_LAYER_BIT(layer);
        status = network_add_branch(
            network, previous_node, node_id, via->net, previous_layer,
            span, PCB_NETWORK_BRANCH_VIA_BARREL, source);
        if (status != PCB_NETWORK_OK)
          return status;
        network->electrical_parameters_complete = false;
        network_sat_inc(&network->unsupported_branch_count);
      }
      previous_node = node_id;
      previous_layer = layer;
      ++layer_count;
    }
    network->topology_complete = false;
    network->exact_junctions_complete = false;
    network->electrical_parameters_complete = false;
    network_sat_inc(&network->unsupported_geometry_count);
  }
  return PCB_NETWORK_OK;
}

static G2Status network_track_contact_locus(
    const Board *board, const CopperConnectivityGraph *graph,
    const CopperConnectivityGraphContact *contact,
    G2SegmentContact *out_locus) {
  if (!board || !graph || !contact || !out_locus ||
      contact->node_a >= graph->node_count ||
      contact->node_b >= graph->node_count)
    return G2_ERR_ARGUMENT;

  const CopperBoardObjectRef *a =
      &graph->nodes[contact->node_a].object;
  const CopperBoardObjectRef *b =
      &graph->nodes[contact->node_b].object;
  if (a->kind != COPPER_BOARD_OBJECT_TRACK ||
      b->kind != COPPER_BOARD_OBJECT_TRACK ||
      a->source_index >= board->track_count ||
      b->source_index >= board->track_count)
    return G2_ERR_ARGUMENT;

  const BoardTrack *ta = &board->tracks[a->source_index];
  const BoardTrack *tb = &board->tracks[b->source_index];
  if (ta->net == 0u || ta->net != tb->net ||
      ta->net != contact->net_id || ta->layer != tb->layer ||
      (unsigned)ta->layer >= BOARD_LAYER_COUNT ||
      !board_layer_is_copper(ta->layer) ||
      (contact->common_layers & BOARD_LAYER_BIT(ta->layer)) == 0u)
    return G2_ERR_INVALID_GEOMETRY;

  return g2_segment_contact(ta->a, ta->b, tb->a, tb->b, out_locus);
}

static bool network_contact_is_exact(const Board *board,
                                     const CopperConnectivityGraph *graph,
                                     const CopperConnectivityGraphContact *c) {
  if (!board || !graph || !c || c->node_a >= graph->node_count ||
      c->node_b >= graph->node_count || c->node_a == c->node_b ||
      c->common_layers == 0u)
    return false;
  const CopperConnectivityGraphNode *node_a = &graph->nodes[c->node_a];
  const CopperConnectivityGraphNode *node_b = &graph->nodes[c->node_b];
  const CopperBoardObjectRef *a = &node_a->object;
  const CopperBoardObjectRef *b = &node_b->object;
  if (node_a->net_id == 0u || node_a->net_id != c->net_id ||
      node_b->net_id != c->net_id ||
      (node_a->layer_mask & c->common_layers) != c->common_layers ||
      (node_b->layer_mask & c->common_layers) != c->common_layers)
    return false;
  if (a->kind == COPPER_BOARD_OBJECT_TRACK &&
      b->kind == COPPER_BOARD_OBJECT_TRACK) {
    if (a->source_index >= board->track_count ||
        b->source_index >= board->track_count)
      return false;
    const BoardTrack *ta = &board->tracks[a->source_index];
    const BoardTrack *tb = &board->tracks[b->source_index];
    return ta->layer == tb->layer &&
           network_layer_in_mask(c->common_layers, ta->layer) &&
           (network_same_point(ta->a, tb->a) ||
            network_same_point(ta->a, tb->b) ||
            network_same_point(ta->b, tb->a) ||
            network_same_point(ta->b, tb->b));
  }
  if (a->kind == COPPER_BOARD_OBJECT_TRACK &&
      b->kind == COPPER_BOARD_OBJECT_PAD) {
    if (a->source_index >= board->track_count ||
        b->source_index >= board->pad_count)
      return false;
    const BoardTrack *t = &board->tracks[a->source_index];
    const BoardPad *p = &board->pads[b->source_index];
    return network_layer_in_mask(c->common_layers, t->layer) &&
           network_layer_in_mask(p->layers, t->layer) &&
           (network_same_point(t->a, p->pos) ||
            network_same_point(t->b, p->pos));
  }
  if (a->kind == COPPER_BOARD_OBJECT_PAD &&
      b->kind == COPPER_BOARD_OBJECT_TRACK) {
    CopperConnectivityGraphContact reverse = *c;
    reverse.node_a = c->node_b;
    reverse.node_b = c->node_a;
    return network_contact_is_exact(board, graph, &reverse);
  }
  if (a->kind == COPPER_BOARD_OBJECT_TRACK &&
      b->kind == COPPER_BOARD_OBJECT_VIA) {
    if (a->source_index >= board->track_count ||
        b->source_index >= board->via_count)
      return false;
    const BoardTrack *t = &board->tracks[a->source_index];
    const BoardVia *v = &board->vias[b->source_index];
    return network_layer_in_mask(c->common_layers, t->layer) &&
           (network_same_point(t->a, v->pos) ||
            network_same_point(t->b, v->pos));
  }
  if (a->kind == COPPER_BOARD_OBJECT_VIA &&
      b->kind == COPPER_BOARD_OBJECT_TRACK) {
    CopperConnectivityGraphContact reverse = *c;
    reverse.node_a = c->node_b;
    reverse.node_b = c->node_a;
    return network_contact_is_exact(board, graph, &reverse);
  }
  return false;
}

typedef struct NetworkTrackSplit {
  uint32_t track_index;
  G2RationalParam parameter;
  G2Point point;
  bool junction;
} NetworkTrackSplit;

static bool network_rational_param_valid(G2RationalParam value) {
  return value.denominator != 0u && value.numerator <= value.denominator;
}

static bool network_rational_coord_to_integer(G2RationalCoord value,
                                               G2Nm *out) {
  if (out == NULL || value.denominator == 0u || value.numerator != 0u ||
      value.whole_nm < -G2_COORD_MAX_NM ||
      value.whole_nm > G2_COORD_MAX_NM)
    return false;
  *out = value.whole_nm;
  return true;
}

static int network_track_split_compare(const void *lhs, const void *rhs) {
  const NetworkTrackSplit *a = (const NetworkTrackSplit *)lhs;
  const NetworkTrackSplit *b = (const NetworkTrackSplit *)rhs;
  if (a->track_index < b->track_index) return -1;
  if (a->track_index > b->track_index) return 1;
  int comparison = 0;
  if (g2_rational_param_compare(a->parameter, b->parameter,
                                &comparison) == G2_OK)
    return comparison;
  /* All inserted parameters are validated before qsort. This deterministic
   * fallback keeps the comparator total if an invariant is violated. */
  if (a->parameter.denominator < b->parameter.denominator) return -1;
  if (a->parameter.denominator > b->parameter.denominator) return 1;
  if (a->parameter.numerator < b->parameter.numerator) return -1;
  if (a->parameter.numerator > b->parameter.numerator) return 1;
  return 0;
}

static bool network_split_append(NetworkTrackSplit *splits, size_t capacity,
                                 size_t *count, uint32_t track_index,
                                 G2RationalParam parameter, G2Point point,
                                 bool junction) {
  if (splits == NULL || count == NULL || !network_rational_param_valid(parameter) ||
      *count >= capacity)
    return false;
  splits[*count] = (NetworkTrackSplit){track_index, parameter, point, junction};
  ++*count;
  return true;
}

/* Collect exact integer-coordinate centreline point junctions before tracks
 * are converted into resistance branches. Fractional rational intersections
 * are deliberately not snapped: they remain unresolved until the network can
 * retain rational branch endpoints and evaluate their lengths exactly. */
static CopperPcbNetworkStatus network_collect_track_splits(
    const Board *board, const CopperConnectivityGraph *connectivity,
    Arena *arena, NetworkTrackSplit **out_splits, size_t *out_split_count,
    bool **out_resolved_contacts) {
  if (board == NULL || connectivity == NULL || arena == NULL ||
      out_splits == NULL || out_split_count == NULL ||
      out_resolved_contacts == NULL)
    return PCB_NETWORK_ERR_ARGUMENT;
  *out_splits = NULL;
  *out_split_count = 0u;
  *out_resolved_contacts = NULL;

  if (board->track_count > (SIZE_MAX / 2u) ||
      connectivity->contact_count > (SIZE_MAX / 2u) ||
      board->track_count * 2u > SIZE_MAX - connectivity->contact_count * 2u)
    return PCB_NETWORK_ERR_CAPACITY;
  size_t capacity = board->track_count * 2u +
                    connectivity->contact_count * 2u;
  NetworkTrackSplit *splits = capacity != 0u
      ? (NetworkTrackSplit *)arena_alloc_array(arena, sizeof(*splits), capacity)
      : NULL;
  bool *resolved = connectivity->contact_count != 0u
      ? (bool *)arena_alloc_array(arena, sizeof(*resolved),
                                  connectivity->contact_count)
      : NULL;
  if ((capacity != 0u && splits == NULL) ||
      (connectivity->contact_count != 0u && resolved == NULL))
    return PCB_NETWORK_ERR_MEMORY;
  if (resolved != NULL)
    memset(resolved, 0, connectivity->contact_count * sizeof(*resolved));

  size_t count = 0u;
  const G2RationalParam zero = {0u, 1u};
  const G2RationalParam one = {1u, 1u};
  for (size_t ti = 0u; ti < board->track_count; ++ti) {
    const BoardTrack *track = &board->tracks[ti];
    if (track->net == 0u) continue;
    if (!network_split_append(splits, capacity, &count, (uint32_t)ti,
                              zero, track->a, false) ||
        !network_split_append(splits, capacity, &count, (uint32_t)ti,
                              one, track->b, false))
      return PCB_NETWORK_ERR_CAPACITY;
  }

  for (size_t ci = 0u; ci < connectivity->contact_count; ++ci) {
    const CopperConnectivityGraphContact *contact =
        &connectivity->contacts[ci];
    if (network_contact_is_exact(board, connectivity, contact))
      continue;
    if (contact->node_a >= connectivity->node_count ||
        contact->node_b >= connectivity->node_count)
      continue;
    const CopperBoardObjectRef *a =
        &connectivity->nodes[contact->node_a].object;
    const CopperBoardObjectRef *b =
        &connectivity->nodes[contact->node_b].object;
    if (a->kind != COPPER_BOARD_OBJECT_TRACK ||
        b->kind != COPPER_BOARD_OBJECT_TRACK ||
        a->source_index >= board->track_count ||
        b->source_index >= board->track_count)
      continue;

    G2SegmentContact locus;
    G2Status geometry_status = network_track_contact_locus(
        board, connectivity, contact, &locus);
    if (geometry_status != G2_OK) continue;
    if (locus.kind != G2_SEGMENT_CONTACT_POINT) continue;

    G2Nm x = 0, y = 0;
    if (!network_rational_coord_to_integer(locus.point.x, &x) ||
        !network_rational_coord_to_integer(locus.point.y, &y) ||
        !network_rational_param_valid(locus.t_ab) ||
        !network_rational_param_valid(locus.t_cd))
      continue;

    G2Point point = {x, y};
    if (!network_split_append(splits, capacity, &count, a->source_index,
                              locus.t_ab, point, true) ||
        !network_split_append(splits, capacity, &count, b->source_index,
                              locus.t_cd, point, true))
      return PCB_NETWORK_ERR_CAPACITY;
    resolved[ci] = true;
  }

  if (count > 1u)
    qsort(splits, count, sizeof(*splits), network_track_split_compare);

  /* Collapse duplicate parameters from repeated object contacts while
   * retaining the junction flag. A parameter maps to one exact point on a
   * given source segment; a disagreement is treated as invalid geometry. */
  size_t write = 0u;
  for (size_t read = 0u; read < count; ++read) {
    if (write != 0u &&
        splits[write - 1u].track_index == splits[read].track_index) {
      int comparison = 0;
      if (g2_rational_param_compare(splits[write - 1u].parameter,
                                    splits[read].parameter,
                                    &comparison) != G2_OK)
        return PCB_NETWORK_ERR_GEOMETRY;
      if (comparison == 0) {
        if (!network_same_point(splits[write - 1u].point,
                                splits[read].point))
          return PCB_NETWORK_ERR_GEOMETRY;
        splits[write - 1u].junction =
            splits[write - 1u].junction || splits[read].junction;
        continue;
      }
    }
    if (write != read) splits[write] = splits[read];
    ++write;
  }

  *out_splits = splits;
  *out_split_count = write;
  *out_resolved_contacts = resolved;
  return PCB_NETWORK_OK;
}

static CopperPcbNetworkStatus network_add_track_branches(
    const Board *board, const CopperPcbNetworkOptions *options,
    const NetworkTrackSplit *splits, size_t split_count,
    CopperPcbNetwork *network) {
  if (board == NULL || options == NULL || network == NULL ||
      (split_count != 0u && splits == NULL))
    return PCB_NETWORK_ERR_ARGUMENT;
  size_t cursor = 0u;
  while (cursor < split_count) {
    size_t end = cursor + 1u;
    uint32_t track_index = splits[cursor].track_index;
    if (track_index >= board->track_count) return PCB_NETWORK_ERR_ARGUMENT;
    while (end < split_count && splits[end].track_index == track_index)
      ++end;

    const BoardTrack *track = &board->tracks[track_index];
    if (track->net != 0u) {
      if (!board_layer_is_copper(track->layer) || track->width <= 0 ||
          track->width > G2_COORD_MAX_NM ||
          network_same_point(track->a, track->b)) {
        network->topology_complete = false;
        network->exact_junctions_complete = false;
        network_sat_inc(&network->unsupported_geometry_count);
      } else {
        CopperBoardObjectRef source =
            copper_board_ref_track(board, track_index);
        uint32_t previous_node = UINT32_MAX;
        for (size_t si = cursor; si < end; ++si) {
          uint32_t node_id = 0u;
          CopperPcbNetworkNodeKind node_kind = splits[si].junction
              ? PCB_NETWORK_NODE_JUNCTION
              : PCB_NETWORK_NODE_TRACK_ENDPOINT;
          CopperPcbNetworkStatus node_status = network_get_node(
              network, track->net, track->layer, splits[si].point,
              node_kind, false, source, &node_id);
          if (node_status != PCB_NETWORK_OK) return node_status;
          if (previous_node != UINT32_MAX && node_id != previous_node) {
            CopperPcbNetworkStatus branch_status = network_add_branch(
                network, previous_node, node_id, track->net, track->layer,
                BOARD_LAYER_BIT(track->layer), PCB_NETWORK_BRANCH_TRACK,
                source);
            if (branch_status != PCB_NETWORK_OK) return branch_status;
            CopperPcbNetworkBranch *branch =
                &network->branches[network->branch_count - 1u];
            branch->width_nm = (uint64_t)track->width;
            G2Nm thickness = options->physics
                .copper_thickness_nm_by_layer[(unsigned)track->layer];
            if (thickness <= 0) {
              network->electrical_parameters_complete = false;
              network_sat_inc(&network->unsupported_branch_count);
            } else {
              CopperPcbTrackResistance resistance;
              CopperPcbPhysicsStatus physics_status =
                  copper_pcb_track_resistance(
                      network->nodes[previous_node].position,
                      network->nodes[node_id].position, track->width,
                      thickness, &options->physics.material,
                      options->physics.temperature_milli_c, &resistance);
              if (physics_status != COPPER_PCB_PHYSICS_OK ||
                  !resistance.valid) {
                network->electrical_parameters_complete = false;
                network_sat_inc(&network->unsupported_branch_count);
              } else {
                branch->length_lower_nm = resistance.length_lower_nm;
                branch->length_upper_nm = resistance.length_upper_nm;
                branch->thickness_nm = (uint64_t)thickness;
                branch->resistance_lower_pico_ohm =
                    resistance.resistance_lower_pico_ohm;
                branch->resistance_upper_pico_ohm =
                    resistance.resistance_upper_pico_ohm;
                branch->has_resistance = true;
              }
            }
          }
          previous_node = node_id;
        }
      }
    }
    cursor = end;
  }
  return PCB_NETWORK_OK;
}

static bool network_graph_has_source(
    const CopperConnectivityGraph *graph, CopperBoardObjectKind kind,
    uint32_t source_index) {
  for (size_t i = 0u; i < graph->node_count; ++i) {
    const CopperBoardObjectRef *ref = &graph->nodes[i].object;
    if (ref->kind == kind && ref->source_index == source_index)
      return true;
  }
  return false;
}

static void network_check_graph_source_coverage(
    const Board *board, const CopperConnectivityGraph *graph,
    CopperPcbNetwork *network) {
  for (size_t i = 0u; i < board->pad_count; ++i) {
    const BoardPad *pad = &board->pads[i];
    if (pad->net != 0u &&
        !network_graph_has_source(graph, COPPER_BOARD_OBJECT_PAD,
                                  (uint32_t)i)) {
      network->contact_graph_complete = false;
      network->topology_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
    }
  }
  for (size_t i = 0u; i < board->track_count; ++i) {
    const BoardTrack *track = &board->tracks[i];
    if (track->net != 0u &&
        !network_graph_has_source(graph, COPPER_BOARD_OBJECT_TRACK,
                                  (uint32_t)i)) {
      network->contact_graph_complete = false;
      network->topology_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
    }
  }
  for (size_t i = 0u; i < board->via_count; ++i) {
    const BoardVia *via = &board->vias[i];
    if (via->net != 0u &&
        !network_graph_has_source(graph, COPPER_BOARD_OBJECT_VIA,
                                  (uint32_t)i)) {
      network->contact_graph_complete = false;
      network->topology_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
    }
  }

  /* These conductive object families are deliberately not yet reduced to
   * exact R8 branches. The connectivity graph may know their contacts, but
   * this network builder must not imply that it has represented them. */
  for (size_t i = 0u; i < board->pad_count; ++i) {
    const BoardPad *pad = &board->pads[i];
    if (pad->net != 0u &&
        (pad->shape == BOARD_PAD_CUSTOM || pad->custom_primitive_count != 0u)) {
      network->topology_complete = false;
      network->exact_junctions_complete = false;
    }
  }
  for (size_t i = 0u; i < board->arc_track_count; ++i) {
    if (board->arc_tracks[i].net != 0u) {
      network->topology_complete = false;
      network->exact_junctions_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
    }
  }
  for (size_t i = 0u; i < board->zone_count; ++i) {
    const BoardZone *zone = &board->zones[i];
    if (!zone->is_keepout && zone->net != 0u) {
      network->topology_complete = false;
      network->exact_junctions_complete = false;
      network_sat_inc(&network->unsupported_geometry_count);
    }
  }
}

CopperPcbNetworkStatus copper_pcb_network_build(
    const Board *board, const CopperConnectivityGraph *connectivity,
    const CopperPcbNetworkOptions *options, Arena *arena,
    CopperPcbNetwork *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (!board || !connectivity || !options || !arena || !out ||
      (board->net_count && !board->nets) ||
      (board->track_count && !board->tracks) ||
      (board->pad_count && !board->pads) ||
      (board->via_count && !board->vias) ||
      (board->arc_track_count && !board->arc_tracks) ||
      (board->zone_count && !board->zones) ||
      (connectivity->node_count && !connectivity->nodes) ||
      (connectivity->contact_count && !connectivity->contacts) ||
      connectivity->node_count > connectivity->node_capacity ||
      connectivity->contact_count > connectivity->contact_capacity ||
      options->max_nodes == 0u || options->max_branches == 0u)
    return PCB_NETWORK_ERR_ARGUMENT;
  if (options->max_nodes > SIZE_MAX / sizeof(*out->nodes) ||
      options->max_branches > SIZE_MAX / sizeof(*out->branches))
    return PCB_NETWORK_ERR_CAPACITY;
  out->nodes = (CopperPcbNetworkNode *)arena_alloc_array(
      arena, sizeof(*out->nodes), options->max_nodes);
  out->branches = (CopperPcbNetworkBranch *)arena_alloc_array(
      arena, sizeof(*out->branches), options->max_branches);
  if (!out->nodes || !out->branches)
    return PCB_NETWORK_ERR_MEMORY;
  out->node_capacity = options->max_nodes;
  out->branch_capacity = options->max_branches;
  out->topology_complete = true;
  out->electrical_parameters_complete = true;
  out->exact_junctions_complete = true;
  out->contact_graph_complete = connectivity->complete &&
                                connectivity->contacts_complete &&
                                connectivity->geometry_complete;
  if (!out->contact_graph_complete) {
    out->topology_complete = false;
    out->exact_junctions_complete = false;
  }
  network_check_graph_source_coverage(board, connectivity, out);
  if (options->require_complete_contact_graph && !out->contact_graph_complete) {
    out->coverage = PCB_NETWORK_UNVERIFIED;
    out->complete = false;
    return PCB_NETWORK_PARTIAL;
  }

  NetworkTrackSplit *track_splits = NULL;
  size_t track_split_count = 0u;
  bool *resolved_track_contacts = NULL;
  CopperPcbNetworkStatus status = network_collect_track_splits(
      board, connectivity, arena, &track_splits, &track_split_count,
      &resolved_track_contacts);
  if (status != PCB_NETWORK_OK) return status;
  status = network_add_track_branches(board, options, track_splits,
                                      track_split_count, out);
  if (status != PCB_NETWORK_OK) return status;
  status = network_add_pad_terminals(board, options, out);
  if (status != PCB_NETWORK_OK)
    return status;
  status = network_add_via_transitions(board, options, out);
  if (status != PCB_NETWORK_OK)
    return status;

  for (size_t ci = 0u; ci < connectivity->contact_count; ++ci) {
    const CopperConnectivityGraphContact *contact =
        &connectivity->contacts[ci];
    if (resolved_track_contacts != NULL && resolved_track_contacts[ci]) {
      network_sat_inc(&out->centerline_point_contact_count);
      continue;
    }
    if (network_contact_is_exact(board, connectivity, contact))
      continue;

    if (contact->node_a < connectivity->node_count &&
        contact->node_b < connectivity->node_count &&
        connectivity->nodes[contact->node_a].object.kind ==
            COPPER_BOARD_OBJECT_TRACK &&
        connectivity->nodes[contact->node_b].object.kind ==
            COPPER_BOARD_OBJECT_TRACK) {
      G2SegmentContact locus;
      G2Status geometry_status = network_track_contact_locus(
          board, connectivity, contact, &locus);
      if (geometry_status == G2_OK) {
        if (locus.kind == G2_SEGMENT_CONTACT_POINT)
          network_sat_inc(&out->centerline_point_contact_count);
        else if (locus.kind == G2_SEGMENT_CONTACT_OVERLAP)
          network_sat_inc(&out->centerline_overlap_contact_count);
        else
          network_sat_inc(&out->stroke_only_contact_count);
      } else {
        network_sat_inc(&out->unsupported_geometry_count);
      }
    }

    network_sat_inc(&out->unresolved_contact_count);
    network_sat_inc(&out->unresolved_junction_count);
    out->topology_complete = false;
    out->exact_junctions_complete = false;
  }
  if (connectivity->dropped_contact_count != 0u) {
    out->contact_graph_complete = false;
    out->topology_complete = false;
    out->exact_junctions_complete = false;
  }
  out->complete = out->contact_graph_complete && out->topology_complete &&
                  out->exact_junctions_complete &&
                  out->electrical_parameters_complete;
  if (out->complete) {
    out->coverage = PCB_NETWORK_COMPLETE;
    return PCB_NETWORK_OK;
  }
  out->coverage = (!out->topology_complete || !out->contact_graph_complete ||
                   !out->exact_junctions_complete)
                      ? PCB_NETWORK_UNVERIFIED
                      : PCB_NETWORK_PARTIAL_COVERAGE;
  return PCB_NETWORK_PARTIAL;
}

const char *copper_pcb_network_status_name(CopperPcbNetworkStatus status) {
  switch (status) {
  case PCB_NETWORK_OK: return "OK";
  case PCB_NETWORK_PARTIAL: return "PARTIAL";
  case PCB_NETWORK_ERR_ARGUMENT: return "ERR_ARGUMENT";
  case PCB_NETWORK_ERR_MEMORY: return "ERR_MEMORY";
  case PCB_NETWORK_ERR_GEOMETRY: return "ERR_GEOMETRY";
  case PCB_NETWORK_ERR_CAPACITY: return "ERR_CAPACITY";
  default: return "UNKNOWN_STATUS";
  }
}

const char *copper_pcb_network_coverage_name(CopperPcbNetworkCoverage coverage) {
  switch (coverage) {
  case PCB_NETWORK_COMPLETE: return "COMPLETE";
  case PCB_NETWORK_PARTIAL_COVERAGE: return "PARTIAL_COVERAGE";
  case PCB_NETWORK_UNVERIFIED: return "UNVERIFIED";
  default: return "UNKNOWN_COVERAGE";
  }
}


const char *copper_pcb_network_branch_kind_name(CopperPcbNetworkBranchKind kind) {
  switch (kind) {
  case PCB_NETWORK_BRANCH_TRACK: return "TRACK";
  case PCB_NETWORK_BRANCH_ARC_TRACK: return "ARC_TRACK";
  case PCB_NETWORK_BRANCH_VIA_BARREL: return "VIA_BARREL";
  case PCB_NETWORK_BRANCH_ZONE: return "ZONE";
  case PCB_NETWORK_BRANCH_CONTACT: return "CONTACT";
  case PCB_NETWORK_BRANCH_PAD_PLATING: return "PAD_PLATING";
  default: return "INVALID";
  }
}
