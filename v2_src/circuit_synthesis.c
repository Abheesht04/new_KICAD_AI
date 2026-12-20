
#include "circuit_synthesis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct WorkEndpoint {
  const char *reference;
  const char *symbol_pin;

  size_t original_index;
  size_t parent;

  bool is_no_connect;
  bool is_net_member;

  const CopperCircuitNoConnectConstraint *no_connect_constraint;
} WorkEndpoint;

typedef struct WorkEdge {
  size_t endpoint_a_original;
  size_t endpoint_b_original;

  const CopperCircuitSameNetConstraint *constraint;
  bool valid;
} WorkEdge;

typedef struct WorkLabel {
  const char *name;
  size_t endpoint_index;
} WorkLabel;

typedef struct WorkRoot {
  const char *name;
  const char *purpose;

  size_t endpoint_count;
  size_t edge_count;
  size_t no_connect_count;

  bool name_generated;
  bool has_net;
  bool has_no_connect;
  bool conflicted;
  bool purpose_conflicted;
} WorkRoot;

static bool text_present(const char *text) {
  if (!text)
    return false;

  while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
    ++text;
  }

  return *text != '\0';
}

static bool text_equal_ci(const char *a, const char *b) {
  if (!a || !b)
    return a == b;

  while (*a && *b) {
    unsigned char ca = (unsigned char)*a++;
    unsigned char cb = (unsigned char)*b++;

    if (ca >= 'A' && ca <= 'Z')
      ca = (unsigned char)(ca - 'A' + 'a');

    if (cb >= 'A' && cb <= 'Z')
      cb = (unsigned char)(cb - 'A' + 'a');

    if (ca != cb)
      return false;
  }

  return *a == '\0' && *b == '\0';
}

static bool pin_selector_matches(const KicadSymbolPin *pin, bool has_unit,
                                 uint32_t unit, bool has_body_style,
                                 uint32_t body_style) {
  if (!pin)
    return false;

  if (has_unit && pin->unit != unit)
    return false;

  if (has_body_style && pin->body_style != body_style)
    return false;

  return true;
}

static const CopperCircuitComponentBinding *
find_component(const CopperCircuitFunctionalGraph *graph, const char *reference,
               bool *ambiguous) {
  const CopperCircuitComponentBinding *match = NULL;

  if (ambiguous)
    *ambiguous = false;

  if (!graph || !text_present(reference))
    return NULL;

  for (size_t i = 0; i < graph->component_count; ++i) {
    const CopperCircuitComponentBinding *component = &graph->components[i];

    if (!text_equal_ci(component->reference, reference))
      continue;

    if (match) {
      if (ambiguous)
        *ambiguous = true;

      return NULL;
    }

    match = component;
  }

  return match;
}

static size_t
count_symbol_pin_matches(const CopperCircuitComponentBinding *component,
                         const char *number, bool has_unit, uint32_t unit,
                         bool has_body_style, uint32_t body_style,
                         const KicadSymbolPin **out_pin) {
  size_t count = 0u;

  if (out_pin)
    *out_pin = NULL;

  if (!component || !number || !component->effective_symbol_pins) {
    return 0u;
  }

  for (size_t i = 0; i < component->effective_symbol_pin_count; ++i) {

    const KicadSymbolPin *pin = &component->effective_symbol_pins[i];

    if (!pin->number || strcmp(pin->number, number) != 0) {
      continue;
    }

    if (!pin_selector_matches(pin, has_unit, unit, has_body_style,
                              body_style)) {
      continue;
    }

    ++count;

    if (count == 1u && out_pin)
      *out_pin = pin;
  }

  if (count != 1u && out_pin)
    *out_pin = NULL;

  return count;
}

/*
 * The existing CopperNetProposal identifies pins by reference + number.
 * It cannot currently represent a unit/body-style selector.
 *
 * Therefore a duplicated number across effective KiCad symbol pins
 * is not safe to emit, even when the caller supplied a selector.
 */
static bool
symbol_pin_number_is_unique(const CopperCircuitComponentBinding *component,
                            const char *number) {
  size_t count = 0u;

  for (size_t i = 0; i < component->effective_symbol_pin_count; ++i) {

    const KicadSymbolPin *pin = &component->effective_symbol_pins[i];

    if (pin->number && strcmp(pin->number, number) == 0) {
      ++count;
    }
  }

  return count == 1u;
}

static size_t
resolve_logical_terminal(const CopperCircuitComponentBinding *component,
                         const CopperCircuitPinRef *endpoint,
                         const KicadSymbolPin **out_pin) {
  size_t count = 0u;

  if (out_pin)
    *out_pin = NULL;

  if (!component || !endpoint || !text_present(endpoint->logical_terminal)) {
    return 0u;
  }

  /*
   * First use catalogue/profile mappings.
   * These map a functional terminal to a KiCad symbol pin.
   */
  if (component->part && component->part->pins && component->part->pin_count) {

    for (size_t i = 0; i < component->part->pin_count; ++i) {

      const PartPinMap *map = &component->part->pins[i];

      if (!text_equal_ci(map->terminal, endpoint->logical_terminal)) {
        continue;
      }

      if (!text_present(map->symbol_pin))
        continue;

      if (endpoint->has_symbol_unit && map->has_symbol_unit &&
          endpoint->symbol_unit != map->symbol_unit) {
        continue;
      }

      if (endpoint->has_body_style && map->has_body_style &&
          endpoint->body_style != map->body_style) {
        continue;
      }

      bool has_unit = endpoint->has_symbol_unit || map->has_symbol_unit;

      uint32_t unit =
          endpoint->has_symbol_unit ? endpoint->symbol_unit : map->symbol_unit;

      bool has_body_style = endpoint->has_body_style || map->has_body_style;

      uint32_t body_style =
          endpoint->has_body_style ? endpoint->body_style : map->body_style;

      const KicadSymbolPin *pin = NULL;

      size_t pin_count =
          count_symbol_pin_matches(component, map->symbol_pin, has_unit, unit,
                                   has_body_style, body_style, &pin);

      if (pin_count != 1u || !pin)
        continue;

      ++count;

      if (count == 1u && out_pin)
        *out_pin = pin;
    }

    if (count != 0u) {
      if (count != 1u && out_pin)
        *out_pin = NULL;

      return count;
    }
  }

  /*
   * Fallback: exact logical terminal versus the effective
   * KiCad pin number or pin name.
   *
   * It must be unique. No substring or fuzzy matching here.
   */
  for (size_t i = 0; i < component->effective_symbol_pin_count; ++i) {

    const KicadSymbolPin *pin = &component->effective_symbol_pins[i];

    if (!pin_selector_matches(pin, endpoint->has_symbol_unit,
                              endpoint->symbol_unit, endpoint->has_body_style,
                              endpoint->body_style)) {
      continue;
    }

    bool number_match = text_equal_ci(pin->number, endpoint->logical_terminal);

    bool name_match = text_equal_ci(pin->name, endpoint->logical_terminal);

    if (!number_match && !name_match)
      continue;

    ++count;

    if (count == 1u && out_pin)
      *out_pin = pin;
  }

  if (count != 1u && out_pin)
    *out_pin = NULL;

  return count;
}

typedef enum EndpointResolveResult {
  ENDPOINT_RESOLVE_OK = 0,
  ENDPOINT_RESOLVE_COMPONENT_MISSING,
  ENDPOINT_RESOLVE_COMPONENT_AMBIGUOUS,
  ENDPOINT_RESOLVE_INVENTORY_INCOMPLETE,
  ENDPOINT_RESOLVE_PIN_MISSING,
  ENDPOINT_RESOLVE_PIN_AMBIGUOUS,
  ENDPOINT_RESOLVE_TERMINAL_MISSING,
  ENDPOINT_RESOLVE_TERMINAL_AMBIGUOUS,
  ENDPOINT_RESOLVE_TERMINAL_PIN_CONFLICT
} EndpointResolveResult;

static EndpointResolveResult
resolve_endpoint(const CopperCircuitFunctionalGraph *graph,
                 const CopperCircuitPinRef *endpoint,
                 const char **out_reference, const char **out_pin) {
  bool component_ambiguous = false;

  if (!endpoint || !text_present(endpoint->reference) ||
      (!text_present(endpoint->logical_terminal) &&
       !text_present(endpoint->symbol_pin))) {
    return ENDPOINT_RESOLVE_PIN_MISSING;
  }

  const CopperCircuitComponentBinding *component =
      find_component(graph, endpoint->reference, &component_ambiguous);

  if (component_ambiguous)
    return ENDPOINT_RESOLVE_COMPONENT_AMBIGUOUS;

  if (!component)
    return ENDPOINT_RESOLVE_COMPONENT_MISSING;

  if (!component->symbol_pin_inventory_complete ||
      !component->effective_symbol_pins ||
      component->effective_symbol_pin_count == 0u) {
    return ENDPOINT_RESOLVE_INVENTORY_INCOMPLETE;
  }

  const KicadSymbolPin *selected_pin = NULL;

  if (text_present(endpoint->symbol_pin)) {
    size_t matches = count_symbol_pin_matches(
        component, endpoint->symbol_pin, endpoint->has_symbol_unit,
        endpoint->symbol_unit, endpoint->has_body_style, endpoint->body_style,
        &selected_pin);

    if (matches == 0u)
      return ENDPOINT_RESOLVE_PIN_MISSING;

    if (matches != 1u || !selected_pin)
      return ENDPOINT_RESOLVE_PIN_AMBIGUOUS;

    if (text_present(endpoint->logical_terminal)) {
      const KicadSymbolPin *logical_pin = NULL;

      size_t logical_matches =
          resolve_logical_terminal(component, endpoint, &logical_pin);

      if (logical_matches == 0u)
        return ENDPOINT_RESOLVE_TERMINAL_MISSING;

      if (logical_matches != 1u || !logical_pin)
        return ENDPOINT_RESOLVE_TERMINAL_AMBIGUOUS;

      if (strcmp(logical_pin->number, selected_pin->number) != 0) {
        return ENDPOINT_RESOLVE_TERMINAL_PIN_CONFLICT;
      }
    }

  } else {
    size_t matches =
        resolve_logical_terminal(component, endpoint, &selected_pin);

    if (matches == 0u)
      return ENDPOINT_RESOLVE_TERMINAL_MISSING;

    if (matches != 1u || !selected_pin)
      return ENDPOINT_RESOLVE_TERMINAL_AMBIGUOUS;
  }

  if (!text_present(selected_pin->number))
    return ENDPOINT_RESOLVE_PIN_MISSING;

  /*
   * Current intent/topology representation uses only pin number.
   * Do not lose a multi-unit identity during proposal generation.
   */
  if (!symbol_pin_number_is_unique(component, selected_pin->number)) {
    return ENDPOINT_RESOLVE_PIN_AMBIGUOUS;
  }

  *out_reference = component->reference;
  *out_pin = selected_pin->number;

  return ENDPOINT_RESOLVE_OK;
}

static size_t uf_find(WorkEndpoint *endpoints, size_t index) {
  size_t root = index;

  while (endpoints[root].parent != root)
    root = endpoints[root].parent;

  while (endpoints[index].parent != index) {
    size_t next = endpoints[index].parent;
    endpoints[index].parent = root;
    index = next;
  }

  return root;
}

static void uf_union(WorkEndpoint *endpoints, size_t a, size_t b) {
  size_t root_a = uf_find(endpoints, a);
  size_t root_b = uf_find(endpoints, b);

  if (root_a == root_b)
    return;

  /* Deterministic root selection. */
  if (root_a < root_b)
    endpoints[root_b].parent = root_a;
  else
    endpoints[root_a].parent = root_b;
}

static int endpoint_compare(const void *left, const void *right) {
  const WorkEndpoint *a = (const WorkEndpoint *)left;
  const WorkEndpoint *b = (const WorkEndpoint *)right;

  int reference_order = strcmp(a->reference, b->reference);

  if (reference_order != 0)
    return reference_order;

  int pin_order = strcmp(a->symbol_pin, b->symbol_pin);

  if (pin_order != 0)
    return pin_order;

  if (a->original_index < b->original_index)
    return -1;

  if (a->original_index > b->original_index)
    return 1;

  return 0;
}

static int label_compare(const void *left, const void *right) {
  const WorkLabel *a = (const WorkLabel *)left;
  const WorkLabel *b = (const WorkLabel *)right;

  int name_order = strcmp(a->name, b->name);

  if (name_order != 0)
    return name_order;

  if (a->endpoint_index < b->endpoint_index)
    return -1;

  if (a->endpoint_index > b->endpoint_index)
    return 1;

  return 0;
}

static bool add_issue(CopperCircuitSynthesisResult *out, size_t capacity,
                      CopperCircuitSynthesisIssueCode code,
                      const char *reference, const char *pin,
                      const char *net_name, const char *message) {
  if (out->issue_count >= capacity)
    return false;

  CopperCircuitSynthesisIssue *issue = &out->issues[out->issue_count++];

  issue->code = code;
  issue->reference = reference;
  issue->pin = pin;
  issue->net_name = net_name;
  issue->message = message;

  return true;
}

static bool
append_endpoint(WorkEndpoint *endpoints, size_t capacity, size_t *count,
                const char *reference, const char *symbol_pin,
                bool is_no_connect, bool is_net_member,
                const CopperCircuitNoConnectConstraint *nc_constraint) {
  if (*count >= capacity)
    return false;

  size_t original = *count;
  WorkEndpoint *endpoint = &endpoints[original];

  memset(endpoint, 0, sizeof(*endpoint));

  endpoint->reference = reference;
  endpoint->symbol_pin = symbol_pin;
  endpoint->original_index = original;
  endpoint->parent = original;
  endpoint->is_no_connect = is_no_connect;
  endpoint->is_net_member = is_net_member;
  endpoint->no_connect_constraint = nc_constraint;

  ++*count;
  return true;
}

static bool append_net_evidence(Arena *arena, const WorkEdge *edges,
                                size_t edge_count, WorkEndpoint *endpoints,
                                size_t endpoint_count, size_t root,
                                CopperPinEvidence **out_evidence,
                                size_t *out_count) {
  size_t count = 0u;

  for (size_t i = 0; i < edge_count; ++i) {
    if (!edges[i].valid)
      continue;

    if (uf_find(endpoints, edges[i].endpoint_a_original) == root) {
      ++count;
    }
  }

  if (count == 0u) {
    *out_evidence = NULL;
    *out_count = 0u;
    return true;
  }

  CopperPinEvidence *evidence =
      (CopperPinEvidence *)arena_alloc_array(arena, sizeof(*evidence), count);

  if (!evidence)
    return false;

  size_t output_index = 0u;

  for (size_t i = 0; i < edge_count; ++i) {
    if (!edges[i].valid)
      continue;

    if (uf_find(endpoints, edges[i].endpoint_a_original) != root) {
      continue;
    }

    const CopperCircuitEvidence *source = &edges[i].constraint->evidence;

    CopperPinEvidence *target = &evidence[output_index++];

    target->kind = source->kind;
    target->source_path = source->source_path;
    target->source_sha256 = source->source_sha256;
    target->source_row = source->source_row;
    target->source_field = source->source_field
                               ? source->source_field
                               : "functional-same-net-constraint";
    target->raw_value = source->raw_value ? source->raw_value
                                          : edges[i].constraint->description;
  }

  (void)endpoint_count;

  *out_evidence = evidence;
  *out_count = output_index;

  return true;
}

static const char *make_generated_net_name(Arena *arena, const char *prefix,
                                           size_t index) {
  char temporary[128];

  int written =
      snprintf(temporary, sizeof(temporary), "%s_%06zu", prefix, index);

  if (written < 0 || (size_t)written >= sizeof(temporary)) {
    return NULL;
  }

  size_t length = (size_t)written;

  char *result = (char *)arena_alloc(arena, length + 1u);

  if (!result)
    return NULL;

  memcpy(result, temporary, length + 1u);
  return result;
}

static bool name_already_used(const WorkRoot *roots, size_t endpoint_count,
                              const char *name) {
  for (size_t i = 0; i < endpoint_count; ++i) {
    if (roots[i].name && strcmp(roots[i].name, name) == 0) {
      return true;
    }
  }

  return false;
}

CopperCircuitSynthesisStatus
copper_circuit_synthesize(Arena *arena,
                          const CopperCircuitFunctionalGraph *graph,
                          const CopperCircuitSynthesisOptions *options,
                          CopperCircuitSynthesisResult *out) {
  if (!arena || !graph || !out)
    return COPPER_CIRCUIT_SYNTHESIS_ERR_ARGUMENT;

  memset(out, 0, sizeof(*out));

  if (graph->version != COPPER_CIRCUIT_SYNTHESIS_VERSION ||
      (graph->component_count && !graph->components) ||
      (graph->same_net_constraint_count && !graph->same_net_constraints) ||
      (graph->no_connect_constraint_count && !graph->no_connect_constraints)) {
    return COPPER_CIRCUIT_SYNTHESIS_ERR_ARGUMENT;
  }

  out->sources_unchanged = graph->sources_unchanged;
  out->all_proposals_reviewed = true;

  size_t edge_capacity = graph->same_net_constraint_count;
  size_t nc_capacity = graph->no_connect_constraint_count;

  if (edge_capacity > SIZE_MAX / 2u)
    return COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT;

  size_t endpoint_capacity = edge_capacity * 2u;

  if (nc_capacity > SIZE_MAX - endpoint_capacity)
    return COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT;

  endpoint_capacity += nc_capacity;

  size_t inventory_pin_count = 0u;
  for (size_t i = 0; i < graph->component_count; ++i) {
    const CopperCircuitComponentBinding *component = &graph->components[i];
    if (component->effective_symbol_pin_count >
        SIZE_MAX - inventory_pin_count)
      return COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT;
    inventory_pin_count += component->effective_symbol_pin_count;
  }

  if (endpoint_capacity > UINT32_MAX ||
      endpoint_capacity > SIZE_MAX / sizeof(WorkEndpoint)) {
    return COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT;
  }

  size_t issue_capacity = endpoint_capacity;
  if (inventory_pin_count > SIZE_MAX - issue_capacity)
    return COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT;
  issue_capacity += inventory_pin_count;
  if (issue_capacity > SIZE_MAX - 16u ||
      graph->component_count > SIZE_MAX - issue_capacity - 16u)
    return COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT;
  issue_capacity += graph->component_count + 16u;

  size_t endpoint_storage_capacity = endpoint_capacity ? endpoint_capacity : 1u;

  WorkEndpoint *endpoints = (WorkEndpoint *)arena_alloc_array(
      arena, sizeof(*endpoints), endpoint_storage_capacity);

  WorkEdge *edges = edge_capacity
                        ? (WorkEdge *)arena_alloc_array(
                              arena, sizeof(*edges), edge_capacity)
                        : NULL;

  WorkLabel *labels = edge_capacity
                          ? (WorkLabel *)arena_alloc_array(
                                arena, sizeof(*labels), edge_capacity)
                          : NULL;

  size_t *remap = (size_t *)arena_alloc_array(
      arena, sizeof(*remap), endpoint_storage_capacity);

  WorkRoot *roots = (WorkRoot *)arena_alloc_array(
      arena, sizeof(*roots), endpoint_storage_capacity);

  out->issues = (CopperCircuitSynthesisIssue *)arena_alloc_array(
      arena, sizeof(*out->issues), issue_capacity);

  out->proposals = (CopperNetProposal *)arena_alloc_array(
      arena, sizeof(*out->proposals), endpoint_storage_capacity);

  out->nets = (CopperCircuitSynthesizedNet *)arena_alloc_array(
      arena, sizeof(*out->nets), endpoint_storage_capacity);

  if (!endpoints || (edge_capacity && (!edges || !labels)) || !remap ||
      !roots || !out->issues || !out->proposals || !out->nets) {
    return COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY;
  }

  memset(endpoints, 0, endpoint_storage_capacity * sizeof(*endpoints));
  memset(roots, 0, endpoint_storage_capacity * sizeof(*roots));

  size_t endpoint_count = 0u;
  size_t edge_count = 0u;
  size_t label_count = 0u;

  /*
   * Without verified source integrity, do not create new
   * connectivity claims from potentially stale input.
   */
  if (!graph->sources_unchanged) {
    (void)add_issue(out, issue_capacity,
                    COPPER_CIRCUIT_ISSUE_SOURCE_EVIDENCE_MISSING, NULL, NULL,
                    NULL, "Input source integrity has not been verified.");

    out->status = COPPER_CIRCUIT_SYNTHESIS_PARTIAL;
    out->connectivity_complete = false;
    return out->status;
  }

  /*
   * Stage 1: resolve same-net constraint endpoints.
   */
  for (size_t i = 0; i < graph->same_net_constraint_count; ++i) {

    const CopperCircuitSameNetConstraint *constraint =
        &graph->same_net_constraints[i];

    ++out->constraints_read;

    const char *ref_a = NULL;
    const char *pin_a = NULL;
    const char *ref_b = NULL;
    const char *pin_b = NULL;

    EndpointResolveResult result_a =
        resolve_endpoint(graph, &constraint->endpoint_a, &ref_a, &pin_a);

    EndpointResolveResult result_b =
        resolve_endpoint(graph, &constraint->endpoint_b, &ref_b, &pin_b);

    if (result_a != ENDPOINT_RESOLVE_OK || result_b != ENDPOINT_RESOLVE_OK) {

      const char *ref = result_a != ENDPOINT_RESOLVE_OK
                            ? constraint->endpoint_a.reference
                            : constraint->endpoint_b.reference;

      const char *pin = result_a != ENDPOINT_RESOLVE_OK
                            ? constraint->endpoint_a.symbol_pin
                            : constraint->endpoint_b.symbol_pin;

      CopperCircuitSynthesisIssueCode code = COPPER_CIRCUIT_ISSUE_PIN_NOT_FOUND;

      const char *message = "A functional endpoint could not be resolved.";

      EndpointResolveResult failed =
          result_a != ENDPOINT_RESOLVE_OK ? result_a : result_b;

      switch (failed) {
      case ENDPOINT_RESOLVE_COMPONENT_MISSING:
        code = COPPER_CIRCUIT_ISSUE_COMPONENT_NOT_FOUND;
        message = "Component reference is not present in the resolved design.";
        break;

      case ENDPOINT_RESOLVE_COMPONENT_AMBIGUOUS:
        code = COPPER_CIRCUIT_ISSUE_COMPONENT_AMBIGUOUS;
        message =
            "Component reference resolves to multiple component bindings.";
        break;

      case ENDPOINT_RESOLVE_INVENTORY_INCOMPLETE:
        code = COPPER_CIRCUIT_ISSUE_PIN_INVENTORY_INCOMPLETE;
        message = "Effective KiCad symbol pin inventory is incomplete.";
        break;

      case ENDPOINT_RESOLVE_PIN_MISSING:
        code = COPPER_CIRCUIT_ISSUE_PIN_NOT_FOUND;
        message = "Explicit symbol pin does not exist.";
        break;

      case ENDPOINT_RESOLVE_PIN_AMBIGUOUS:
        code = COPPER_CIRCUIT_ISSUE_PIN_AMBIGUOUS;
        message =
            "Symbol pin identity is ambiguous in the current topology model.";
        break;

      case ENDPOINT_RESOLVE_TERMINAL_MISSING:
        code = COPPER_CIRCUIT_ISSUE_TERMINAL_NOT_FOUND;
        message = "Logical terminal could not be mapped to a KiCad symbol pin.";
        break;

      case ENDPOINT_RESOLVE_TERMINAL_AMBIGUOUS:
        code = COPPER_CIRCUIT_ISSUE_TERMINAL_AMBIGUOUS;
        message = "Logical terminal matches multiple symbol pins.";
        break;

      case ENDPOINT_RESOLVE_TERMINAL_PIN_CONFLICT:
        code = COPPER_CIRCUIT_ISSUE_TERMINAL_PIN_CONFLICT;
        message =
            "Logical terminal and explicit symbol pin refer to different pins.";
        break;

      default:
        break;
      }

      (void)add_issue(out, issue_capacity, code, ref, pin, constraint->net_name,
                      message);

      ++out->constraints_rejected;
      continue;
    }

    if (text_equal_ci(ref_a, ref_b) && strcmp(pin_a, pin_b) == 0) {

      (void)add_issue(out, issue_capacity, COPPER_CIRCUIT_ISSUE_SELF_CONNECTION,
                      ref_a, pin_a, constraint->net_name,
                      "A terminal cannot be connected to itself.");

      ++out->constraints_rejected;
      continue;
    }

    size_t original_a = endpoint_count;

    if (!append_endpoint(endpoints, endpoint_capacity, &endpoint_count, ref_a,
                         pin_a, false, true, NULL)) {
      return COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY;
    }

    size_t original_b = endpoint_count;

    if (!append_endpoint(endpoints, endpoint_capacity, &endpoint_count, ref_b,
                         pin_b, false, true, NULL)) {
      return COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY;
    }

    WorkEdge *edge = &edges[edge_count++];

    edge->endpoint_a_original = original_a;
    edge->endpoint_b_original = original_b;
    edge->constraint = constraint;
    edge->valid = true;

    if (text_present(constraint->net_name)) {
      labels[label_count].name = constraint->net_name;
      labels[label_count].endpoint_index = original_a;
      ++label_count;
    }

    ++out->constraints_resolved;
  }

  /*
   * Stage 2: resolve explicit no-connect constraints.
   */
  for (size_t i = 0; i < graph->no_connect_constraint_count; ++i) {

    const CopperCircuitNoConnectConstraint *constraint =
        &graph->no_connect_constraints[i];

    ++out->no_connects_read;

    const char *reference = NULL;
    const char *pin = NULL;

    EndpointResolveResult resolve_status =
        resolve_endpoint(graph, &constraint->endpoint, &reference, &pin);

    if (resolve_status != ENDPOINT_RESOLVE_OK) {
      (void)add_issue(out, issue_capacity, COPPER_CIRCUIT_ISSUE_PIN_NOT_FOUND,
                      constraint->endpoint.reference,
                      constraint->endpoint.symbol_pin, NULL,
                      "Explicit no-connect endpoint could not be resolved.");

      continue;
    }

    if (!append_endpoint(endpoints, endpoint_capacity, &endpoint_count,
                         reference, pin, true, false, constraint)) {
      return COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY;
    }

    ++out->no_connects_resolved;
  }

  /*
   * Stage 3: sort endpoint occurrences and create an original
   * index -> sorted index map.
   */
  qsort(endpoints, endpoint_count, sizeof(*endpoints), endpoint_compare);

  for (size_t i = 0; i < endpoint_count; ++i) {
    remap[endpoints[i].original_index] = i;
    endpoints[i].parent = i;
  }

  for (size_t i = 0; i < edge_count; ++i) {
    edges[i].endpoint_a_original = remap[edges[i].endpoint_a_original];

    edges[i].endpoint_b_original = remap[edges[i].endpoint_b_original];
  }

  for (size_t i = 0; i < label_count; ++i) {
    labels[i].endpoint_index = remap[labels[i].endpoint_index];
  }

  /*
   * Stage 4: merge duplicate physical endpoints.
   * This ensures a reference/pin can only appear once in a net.
   */
  for (size_t i = 1; i < endpoint_count; ++i) {
    if (strcmp(endpoints[i - 1u].reference, endpoints[i].reference) == 0 &&
        strcmp(endpoints[i - 1u].symbol_pin, endpoints[i].symbol_pin) == 0) {

      uf_union(endpoints, i - 1u, i);
    }
  }

  /*
   * Stage 5: merge pairwise same-net constraints.
   */
  for (size_t i = 0; i < edge_count; ++i) {
    if (!edges[i].valid)
      continue;

    uf_union(endpoints, edges[i].endpoint_a_original,
             edges[i].endpoint_b_original);
  }

  /*
   * Equal explicit net names represent the same electrical net,
   * even when declared in separate functional relationships.
   */
  if (label_count > 1u)
    qsort(labels, label_count, sizeof(*labels), label_compare);

  for (size_t i = 1; i < label_count; ++i) {
    if (strcmp(labels[i - 1u].name, labels[i].name) == 0) {
      uf_union(endpoints, labels[i - 1u].endpoint_index,
               labels[i].endpoint_index);
    }
  }

  for (size_t i = 0; i < endpoint_count; ++i)
    (void)uf_find(endpoints, i);

  /*
   * Stage 6: aggregate root metadata.
   */
  for (size_t i = 0; i < endpoint_count; ++i) {
    size_t root = endpoints[i].parent;
    WorkRoot *summary = &roots[root];

    bool first_physical_occurrence =
        i == 0u ||
        strcmp(endpoints[i - 1u].reference, endpoints[i].reference) != 0 ||
        strcmp(endpoints[i - 1u].symbol_pin, endpoints[i].symbol_pin) != 0;

    if (first_physical_occurrence)
      ++summary->endpoint_count;

    if (endpoints[i].is_net_member)
      summary->has_net = true;

    if (endpoints[i].is_no_connect) {
      summary->has_no_connect = true;
      ++summary->no_connect_count;
    }
  }

  for (size_t i = 0; i < edge_count; ++i) {
    if (!edges[i].valid)
      continue;

    size_t root = uf_find(endpoints, edges[i].endpoint_a_original);

    WorkRoot *summary = &roots[root];

    ++summary->edge_count;

    const CopperCircuitSameNetConstraint *constraint = edges[i].constraint;

    if (text_present(constraint->net_name)) {
      if (!summary->name) {
        summary->name = constraint->net_name;
      } else if (strcmp(summary->name, constraint->net_name) != 0) {

        summary->conflicted = true;

        (void)add_issue(out, issue_capacity,
                        COPPER_CIRCUIT_ISSUE_NET_NAME_CONFLICT, NULL, NULL,
                        constraint->net_name,
                        "Connected constraints assign different explicit names "
                        "to the same electrical net.");
      }
    }

    if (text_present(constraint->purpose)) {
      if (!summary->purpose) {
        summary->purpose = constraint->purpose;
      } else if (strcmp(summary->purpose, constraint->purpose) != 0) {

        summary->purpose_conflicted = true;
      }
    }
  }

  /*
   * Stage 7: detect explicit no-connect/net overlap.
   */
  for (size_t i = 0; i < endpoint_count; ++i) {
    if (endpoints[i].parent != i)
      continue;

    WorkRoot *summary = &roots[i];

    if (summary->has_no_connect && summary->has_net) {
      summary->conflicted = true;

      (void)add_issue(
          out, issue_capacity, COPPER_CIRCUIT_ISSUE_NO_CONNECT_CONFLICT,
          endpoints[i].reference, endpoints[i].symbol_pin, summary->name,
          "Terminal is simultaneously assigned to a net and declared "
          "no-connect.");
    }

    if (summary->has_no_connect && summary->no_connect_count > 1u) {

      (void)add_issue(
          out, issue_capacity, COPPER_CIRCUIT_ISSUE_DUPLICATE_NO_CONNECT,
          endpoints[i].reference, endpoints[i].symbol_pin, NULL,
          "Duplicate no-connect claims were collapsed into one proposal.");
    }
  }

  /*
   * Stage 8: assign deterministic names to unnamed nets.
   */
  const char *prefix = options && text_present(options->generated_net_prefix)
                           ? options->generated_net_prefix
                           : "NET";

  size_t generated_index = 1u;

  for (size_t i = 0; i < endpoint_count; ++i) {
    if (endpoints[i].parent != i)
      continue;

    WorkRoot *summary = &roots[i];

    if (!summary->has_net || summary->name)
      continue;

    char *generated = NULL;

    for (;;) {
      generated =
          (char *)make_generated_net_name(arena, prefix, generated_index++);

      if (!generated)
        return COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY;

      if (!name_already_used(roots, endpoint_count, generated)) {
        break;
      }
    }

    summary->name = generated;
    summary->name_generated = true;
  }

  /*
   * Stage 9: materialize net metadata and proposals.
   */
  for (size_t i = 0; i < endpoint_count; ++i) {
    if (endpoints[i].parent != i)
      continue;

    WorkRoot *summary = &roots[i];

    if (summary->has_net) {
      CopperCircuitSynthesizedNet *net = &out->nets[out->net_count++];

      net->name = summary->name;
      net->purpose = summary->purpose;
      net->endpoint_count = summary->endpoint_count;
      net->name_generated = summary->name_generated;
      net->conflicted = summary->conflicted;

      if (summary->purpose_conflicted) {
        (void)add_issue(out, issue_capacity,
                        COPPER_CIRCUIT_ISSUE_NET_NAME_CONFLICT, NULL, NULL,
                        summary->name,
                        "Net purpose declarations conflict. Connectivity is "
                        "retained, but purpose metadata needs review.");
      }

      if (summary->endpoint_count == 1u && options &&
          options->reject_single_endpoint_nets) {
        (void)add_issue(out, issue_capacity,
                        COPPER_CIRCUIT_ISSUE_SINGLE_ENDPOINT_NET, NULL, NULL,
                        summary->name,
                        "Singleton net was rejected by the selected synthesis policy.");
        summary->conflicted = true;
        net->conflicted = true;
      }

      if (summary->conflicted)
        continue;

      CopperPinEvidence *evidence = NULL;
      size_t evidence_count = 0u;

      if (!append_net_evidence(arena, edges, edge_count, endpoints,
                               endpoint_count, i, &evidence, &evidence_count)) {
        return COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY;
      }

      for (size_t j = 0; j < endpoint_count; ++j) {
        if (uf_find(endpoints, j) != i)
          continue;

        bool first_physical_occurrence =
            j == 0u ||
            strcmp(endpoints[j - 1u].reference, endpoints[j].reference) != 0 ||
            strcmp(endpoints[j - 1u].symbol_pin, endpoints[j].symbol_pin) != 0;

        if (!first_physical_occurrence)
          continue;

        CopperNetProposal *proposal = &out->proposals[out->proposal_count++];

        memset(proposal, 0, sizeof(*proposal));

        proposal->reference = endpoints[j].reference;
        proposal->symbol_pin = endpoints[j].symbol_pin;
        proposal->kind = COPPER_NET_PROPOSAL_ASSIGN_NET;
        proposal->net_name = summary->name;
        proposal->purpose = summary->purpose;
        proposal->net_name_generated = summary->name_generated;
        proposal->evidence = evidence;
        proposal->evidence_count = evidence_count;
        proposal->review_state = COPPER_PIN_REVIEW_PENDING;
      }

    } else if (summary->has_no_connect && !summary->conflicted) {

      const CopperCircuitNoConnectConstraint *source = NULL;

      for (size_t j = 0; j < endpoint_count; ++j) {
        if (uf_find(endpoints, j) == i && endpoints[j].no_connect_constraint) {
          source = endpoints[j].no_connect_constraint;
          break;
        }
      }

      if (!source)
        continue;

      CopperPinEvidence *evidence =
          (CopperPinEvidence *)arena_alloc(arena, sizeof(*evidence));

      if (!evidence)
        return COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY;

      evidence->kind = source->evidence.kind;
      evidence->source_path = source->evidence.source_path;
      evidence->source_sha256 = source->evidence.source_sha256;
      evidence->source_row = source->evidence.source_row;
      evidence->source_field = source->evidence.source_field
                                   ? source->evidence.source_field
                                   : "explicit-no-connect";
      evidence->raw_value = source->evidence.raw_value
                                ? source->evidence.raw_value
                                : source->description;

      for (size_t j = 0; j < endpoint_count; ++j) {
        if (uf_find(endpoints, j) != i)
          continue;

        bool first_physical_occurrence =
            j == 0u ||
            strcmp(endpoints[j - 1u].reference, endpoints[j].reference) != 0 ||
            strcmp(endpoints[j - 1u].symbol_pin, endpoints[j].symbol_pin) != 0;

        if (!first_physical_occurrence)
          continue;

        CopperNetProposal *proposal = &out->proposals[out->proposal_count++];

        memset(proposal, 0, sizeof(*proposal));

        proposal->reference = endpoints[j].reference;
        proposal->symbol_pin = endpoints[j].symbol_pin;
        proposal->kind = COPPER_NET_PROPOSAL_NO_CONNECT;
        proposal->net_name = NULL;
        proposal->evidence = evidence;
        proposal->evidence_count = 1u;
        proposal->review_state = COPPER_PIN_REVIEW_PENDING;
      }
    }
  }

  out->all_proposals_reviewed = out->proposal_count == 0u;

  /*
   * Connectivity completeness is a pin-inventory property, not merely
   * a statement that the supplied pairwise constraints parsed correctly.
   * Every effective symbol pin must be on a net or explicitly no-connect.
   */
  out->pin_coverage_complete = true;
  for (size_t ci = 0; ci < graph->component_count; ++ci) {
    const CopperCircuitComponentBinding *component = &graph->components[ci];

    if (!text_present(component->reference) ||
        !component->symbol_pin_inventory_complete ||
        !component->effective_symbol_pins ||
        component->effective_symbol_pin_count == 0u) {
      out->pin_coverage_complete = false;
      (void)add_issue(
          out, issue_capacity,
          COPPER_CIRCUIT_ISSUE_PIN_INVENTORY_INCOMPLETE,
          component->reference, NULL, NULL,
          "Component has no complete effective KiCad symbol-pin inventory.");
      continue;
    }

    for (size_t pi = 0; pi < component->effective_symbol_pin_count; ++pi) {
      const KicadSymbolPin *pin = &component->effective_symbol_pins[pi];
      if (!text_present(pin->number)) {
        out->pin_coverage_complete = false;
        ++out->unassigned_pin_count;
        ++out->effective_pins_examined;
        (void)add_issue(out, issue_capacity,
                        COPPER_CIRCUIT_ISSUE_UNASSIGNED_TERMINAL,
                        component->reference, NULL, NULL,
                        "Effective symbol pin has no usable pin number.");
        continue;
      }

      ++out->effective_pins_examined;

      size_t same_number_count = 0u;
      for (size_t pj = 0; pj < component->effective_symbol_pin_count; ++pj) {
        const KicadSymbolPin *other = &component->effective_symbol_pins[pj];
        if (other->number && strcmp(other->number, pin->number) == 0)
          ++same_number_count;
      }
      if (same_number_count > 1u) {
        out->pin_coverage_complete = false;
        ++out->unassigned_pin_count;
        (void)add_issue(
            out, issue_capacity, COPPER_CIRCUIT_ISSUE_PIN_AMBIGUOUS,
            component->reference, pin->number, NULL,
            "This topology version identifies terminals by reference and pin number; repeated pin numbers across units/body styles are not yet representable.");
        continue;
      }

      bool represented = false;
      for (size_t ei = 0; ei < endpoint_count; ++ei) {
        if (text_equal_ci(endpoints[ei].reference, component->reference) &&
            strcmp(endpoints[ei].symbol_pin, pin->number) == 0) {
          represented = true;
          break;
        }
      }

      if (!represented) {
        out->pin_coverage_complete = false;
        ++out->unassigned_pin_count;
        (void)add_issue(
            out, issue_capacity, COPPER_CIRCUIT_ISSUE_UNASSIGNED_TERMINAL,
            component->reference, pin->number, NULL,
            "Symbol pin is neither assigned to a net nor explicitly marked no-connect.");
      }
    }
  }

  out->constraints_complete =
      graph->sources_unchanged && out->constraints_rejected == 0u &&
      out->constraints_resolved == out->constraints_read &&
      out->no_connects_resolved == out->no_connects_read;

  out->connectivity_complete =
      out->constraints_complete && out->pin_coverage_complete &&
      out->issue_count == 0u;

  out->status = out->connectivity_complete ? COPPER_CIRCUIT_SYNTHESIS_OK
                                           : COPPER_CIRCUIT_SYNTHESIS_PARTIAL;

  return out->status;
}

bool copper_circuit_synthesis_attach_review_bundle(
    const CopperCircuitSynthesisResult *result,
    CopperPinReviewBundle *bundle) {
  if (!result || !bundle ||
      result->status == COPPER_CIRCUIT_SYNTHESIS_ERR_ARGUMENT ||
      result->status == COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY ||
      result->status == COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT ||
      (result->proposal_count && !result->proposals) ||
      bundle->net_proposal_count != 0u || bundle->net_proposals != NULL) {
    return false;
  }

  bundle->net_proposals = result->proposals;
  bundle->net_proposal_count = result->proposal_count;
  bundle->source_files_unchanged = result->sources_unchanged;
  bundle->all_proposals_reviewed =
      bundle->mapping_proposal_count == 0u &&
      result->proposal_count == 0u;
  return true;
}

const char *
copper_circuit_synthesis_status_name(CopperCircuitSynthesisStatus status) {
  switch (status) {
  case COPPER_CIRCUIT_SYNTHESIS_OK:
    return "ok";
  case COPPER_CIRCUIT_SYNTHESIS_PARTIAL:
    return "partial";
  case COPPER_CIRCUIT_SYNTHESIS_ERR_ARGUMENT:
    return "argument";
  case COPPER_CIRCUIT_SYNTHESIS_ERR_MEMORY:
    return "memory";
  case COPPER_CIRCUIT_SYNTHESIS_ERR_LIMIT:
    return "limit";
  default:
    return "unknown";
  }
}

const char *
copper_circuit_synthesis_issue_name(CopperCircuitSynthesisIssueCode code) {
  switch (code) {
  case COPPER_CIRCUIT_ISSUE_COMPONENT_NOT_FOUND:
    return "component-not-found";
  case COPPER_CIRCUIT_ISSUE_COMPONENT_AMBIGUOUS:
    return "component-ambiguous";
  case COPPER_CIRCUIT_ISSUE_PIN_INVENTORY_INCOMPLETE:
    return "pin-inventory-incomplete";
  case COPPER_CIRCUIT_ISSUE_PIN_NOT_FOUND:
    return "pin-not-found";
  case COPPER_CIRCUIT_ISSUE_PIN_AMBIGUOUS:
    return "pin-ambiguous";
  case COPPER_CIRCUIT_ISSUE_TERMINAL_NOT_FOUND:
    return "terminal-not-found";
  case COPPER_CIRCUIT_ISSUE_TERMINAL_AMBIGUOUS:
    return "terminal-ambiguous";
  case COPPER_CIRCUIT_ISSUE_TERMINAL_PIN_CONFLICT:
    return "terminal-pin-conflict";
  case COPPER_CIRCUIT_ISSUE_SELF_CONNECTION:
    return "self-connection";
  case COPPER_CIRCUIT_ISSUE_NET_NAME_CONFLICT:
    return "net-name-conflict";
  case COPPER_CIRCUIT_ISSUE_NO_CONNECT_CONFLICT:
    return "no-connect-conflict";
  case COPPER_CIRCUIT_ISSUE_DUPLICATE_NO_CONNECT:
    return "duplicate-no-connect";
  case COPPER_CIRCUIT_ISSUE_SINGLE_ENDPOINT_NET:
    return "single-endpoint-net";
  case COPPER_CIRCUIT_ISSUE_SOURCE_EVIDENCE_MISSING:
    return "source-evidence-missing";
  case COPPER_CIRCUIT_ISSUE_UNASSIGNED_TERMINAL:
    return "unassigned-terminal";
  default:
    return "unknown";
  }
}
