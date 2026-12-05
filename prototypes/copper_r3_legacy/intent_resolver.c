#include "intent_resolver.h"

#include <stdint.h>
#include <string.h>

static PartKind kind_from_string(const char *s) {
  if (!s)
    return PART_KIND_INVALID;
  if (!strcmp(s, "R") || !strcmp(s, "resistor"))
    return PART_KIND_RESISTOR;
  if (!strcmp(s, "C") || !strcmp(s, "capacitor"))
    return PART_KIND_CAPACITOR;
  if (!strcmp(s, "L") || !strcmp(s, "inductor"))
    return PART_KIND_INDUCTOR;
  if (!strcmp(s, "D") || !strcmp(s, "diode"))
    return PART_KIND_DIODE;
  if (!strcmp(s, "Q") || !strcmp(s, "transistor"))
    return PART_KIND_TRANSISTOR;
  if (!strcmp(s, "M") || !strcmp(s, "mosfet"))
    return PART_KIND_MOSFET;
  if (!strcmp(s, "U") || !strcmp(s, "ic") || !strcmp(s, "integrated_circuit"))
    return PART_KIND_IC;
  if (!strcmp(s, "J") || !strcmp(s, "connector"))
    return PART_KIND_CONNECTOR;
  if (!strcmp(s, "S") || !strcmp(s, "switch"))
    return PART_KIND_SWITCH;
  return PART_KIND_INVALID;
}

static size_t find_intent_component(const CopperDesignIntent *intent,
                                    const char *reference) {
  if (!intent || !reference)
    return SIZE_MAX;

  for (size_t i = 0; i < intent->component_count; ++i) {
    if (intent->components[i].reference &&
        strcmp(intent->components[i].reference, reference) == 0) {
      return i;
    }
  }

  return SIZE_MAX;
}

static bool net_exists(const CopperDesignIntent *intent, const char *name) {
  if (!intent || !name)
    return false;

  for (size_t i = 0; i < intent->net_count; ++i) {
    if (intent->nets[i].name && strcmp(intent->nets[i].name, name) == 0) {
      return true;
    }
  }

  return false;
}

static bool part_has_pin(const PartRecord *part, const char *pin) {
  if (!part || !pin || !part->pins)
    return false;

  for (size_t i = 0; i < part->pin_count; ++i) {
    if (part->pins[i].symbol_pin && strcmp(part->pins[i].symbol_pin, pin) == 0)
      return true;
  }

  return false;
}

static bool part_pin_inventory_complete(const PartRecord *part) {
  if (!part || !part->pins || part->pin_count == 0u)
    return false;

  for (size_t i = 0; i < part->pin_count; ++i) {
    const char *symbol_pin = part->pins[i].symbol_pin;
    if (!symbol_pin || symbol_pin[0] == '\0')
      return false;

    for (size_t j = 0; j < i; ++j) {
      if (part->pins[j].symbol_pin &&
          strcmp(part->pins[j].symbol_pin, symbol_pin) == 0)
        return false;
    }
  }

  return true;
}

/* Checks the catalogue's explicit logical-pin -> footprint-pad declarations.
 * The asset resolver separately verifies that the physical pads exist in the
 * selected KiCad footprint file. */
static bool part_footprint_pad_mapping_complete(const PartRecord *part) {
  if (!part_pin_inventory_complete(part))
    return false;

  for (size_t i = 0; i < part->pin_count; ++i) {
    const char *pad = part->pins[i].footprint_pad;
    if (!pad || pad[0] == '\0')
      return false;
  }

  return true;
}

static bool intent_pin_is_connected(const CopperDesignIntent *intent,
                                    const char *reference, const char *pin) {
  if (!intent || !reference || !pin)
    return false;

  for (size_t i = 0; i < intent->connection_count; ++i) {
    const CopperIntentConnection *conn = &intent->connections[i];

    if (conn->reference && conn->pin &&
        strcmp(conn->reference, reference) == 0 &&
        strcmp(conn->pin, pin) == 0) {
      return true;
    }
  }

  return false;
}

static bool intent_no_connect_is_duplicate(const CopperDesignIntent *intent,
                                           size_t current_index) {
  if (!intent || current_index >= intent->no_connect_count)
    return false;

  const CopperIntentNoConnect *current = &intent->no_connects[current_index];

  if (!current->reference || !current->pin)
    return false;

  for (size_t i = 0; i < current_index; ++i) {
    const CopperIntentNoConnect *previous = &intent->no_connects[i];

    if (previous->reference && previous->pin &&
        strcmp(previous->reference, current->reference) == 0 &&
        strcmp(previous->pin, current->pin) == 0) {
      return true;
    }
  }

  return false;
}

static bool intent_connection_is_duplicate(const CopperDesignIntent *intent,
                                           size_t current_index) {
  if (!intent || current_index >= intent->connection_count)
    return false;

  const CopperIntentConnection *current = &intent->connections[current_index];

  if (!current->reference || !current->pin)
    return false;

  for (size_t i = 0; i < current_index; ++i) {
    const CopperIntentConnection *previous = &intent->connections[i];

    if (previous->reference && previous->pin &&
        strcmp(previous->reference, current->reference) == 0 &&
        strcmp(previous->pin, current->pin) == 0) {
      return true;
    }
  }

  return false;
}

static bool issue_capacity_add(size_t *capacity, size_t item_count,
                               size_t issues_per_item) {
  if (!capacity || issues_per_item == 0u)
    return false;

  if (item_count > (SIZE_MAX - *capacity) / issues_per_item)
    return false;

  *capacity += item_count * issues_per_item;
  return true;
}

static bool add_issue(CopperIntentResolution *out,
                      CopperIntentResolveIssueCode code, const char *reference,
                      const char *pin, const char *net, const char *message) {
  if (!out || !out->issues || out->issue_count >= out->issue_capacity) {
    if (out && out->dropped_issue_count < SIZE_MAX)
      ++out->dropped_issue_count;
    return false;
  }

  CopperIntentResolveIssue *issue = &out->issues[out->issue_count++];

  issue->code = code;
  issue->reference = reference;
  issue->pin = pin;
  issue->net = net;
  issue->message = message;

  return true;
}

const char *copper_intent_resolve_status_name(CopperIntentResolveStatus s) {
  switch (s) {
  case COPPER_INTENT_RESOLVE_OK:
    return "OK";
  case COPPER_INTENT_RESOLVE_PARTIAL:
    return "PARTIAL";
  case COPPER_INTENT_RESOLVE_NOT_FOUND:
    return "NOT_FOUND";
  case COPPER_INTENT_RESOLVE_ERR_ARGUMENT:
    return "ERR_ARGUMENT";
  case COPPER_INTENT_RESOLVE_ERR_MEMORY:
    return "ERR_MEMORY";
  default:
    return "UNKNOWN";
  }
}

const char *
copper_intent_resolve_issue_name(CopperIntentResolveIssueCode code) {
  switch (code) {
  case COPPER_INTENT_ISSUE_PART_NOT_FOUND:
    return "PART_NOT_FOUND";

  case COPPER_INTENT_ISSUE_PART_AMBIGUOUS:
    return "PART_AMBIGUOUS";

  case COPPER_INTENT_ISSUE_PART_INCOMPLETE:
    return "PART_INCOMPLETE";

  case COPPER_INTENT_ISSUE_ASSET_UNAVAILABLE:
    return "ASSET_UNAVAILABLE";

  case COPPER_INTENT_ISSUE_PIN_MAP_INCOMPLETE:
    return "PIN_MAP_INCOMPLETE";

  case COPPER_INTENT_ISSUE_UNKNOWN_REFERENCE:
    return "UNKNOWN_REFERENCE";

  case COPPER_INTENT_ISSUE_UNKNOWN_NET:
    return "UNKNOWN_NET";

  case COPPER_INTENT_ISSUE_UNKNOWN_PIN:
    return "UNKNOWN_PIN";

  case COPPER_INTENT_ISSUE_DFM_DEFAULTED:
    return "DFM_DEFAULTED";

  case COPPER_INTENT_ISSUE_DFM_PROFILE_UNVERIFIED:
    return "DFM_PROFILE_UNVERIFIED";

  case COPPER_INTENT_ISSUE_DFM_RULES_NOT_LOADED:
    return "DFM_RULES_NOT_LOADED";

  case COPPER_INTENT_ISSUE_PIN_MAP_UNAVAILABLE:
    return "PIN_MAP_UNAVAILABLE";

  case COPPER_INTENT_ISSUE_DUPLICATE_PIN_ASSIGNMENT:
    return "DUPLICATE_PIN_ASSIGNMENT";

  case COPPER_INTENT_ISSUE_NO_CONNECT_UNKNOWN_REFERENCE:
    return "NO_CONNECT_UNKNOWN_REFERENCE";

  case COPPER_INTENT_ISSUE_NO_CONNECT_PIN_MAP_UNAVAILABLE:
    return "NO_CONNECT_PIN_MAP_UNAVAILABLE";

  case COPPER_INTENT_ISSUE_NO_CONNECT_UNKNOWN_PIN:
    return "NO_CONNECT_UNKNOWN_PIN";

  case COPPER_INTENT_ISSUE_NO_CONNECT_CONNECTION_CONFLICT:
    return "NO_CONNECT_CONNECTION_CONFLICT";

  case COPPER_INTENT_ISSUE_NO_CONNECT_DUPLICATE:
    return "NO_CONNECT_DUPLICATE";

  default:
    return "UNKNOWN_ISSUE";
  }
}

CopperIntentResolveStatus
copper_intent_resolve(Arena *arena, const CopperDesignIntent *intent,
                      const CopperIntentResolverOptions *options,
                      CopperIntentResolution *out) {
  if (!arena || !intent || !options || !out || !options->catalogues ||
      options->catalogue_count == 0u ||
      (options->check_kicad_assets && !options->asset_roots) ||
      (intent->component_count && !intent->components) ||
      (intent->net_count && !intent->nets) ||
      (intent->connection_count && !intent->connections) ||
      (intent->no_connect_count && !intent->no_connects)) {
    return COPPER_INTENT_RESOLVE_ERR_ARGUMENT;
  }

  memset(out, 0, sizeof(*out));
  out->asset_check_requested = options->check_kicad_assets;
  out->component_count = intent->component_count;
  out->components =
      intent->component_count
          ? (CopperIntentResolvedComponent *)arena_alloc_array(
                arena, sizeof(*out->components), intent->component_count)
          : NULL;
  if (intent->component_count && !out->components)
    return COPPER_INTENT_RESOLVE_ERR_MEMORY;

  size_t issue_capacity = 8u;
  if (!issue_capacity_add(&issue_capacity, intent->component_count, 2u) ||
      !issue_capacity_add(&issue_capacity, intent->connection_count, 3u) ||
      !issue_capacity_add(&issue_capacity, intent->no_connect_count, 3u)) {
    return COPPER_INTENT_RESOLVE_ERR_MEMORY;
  }

  out->issue_capacity = issue_capacity;
  out->issues = (CopperIntentResolveIssue *)arena_alloc_array(
      arena, sizeof(*out->issues), issue_capacity);
  if (!out->issues)
    return COPPER_INTENT_RESOLVE_ERR_MEMORY;

  bool all_parts = true;
  bool all_assets_resolved = true;
  bool all_asset_checks_performed = true;
  bool all_connections = true;
  bool all_no_connects = true;

  for (size_t i = 0; i < intent->component_count; ++i) {
    CopperIntentResolvedComponent *rc = &out->components[i];
    const CopperIntentComponent *ic = &intent->components[i];

    memset(rc, 0, sizeof(*rc));
    rc->intent = ic;
    rc->logical_pin_inventory_complete = false;
    rc->footprint_pad_mapping_complete = false;
    rc->pin_map_complete = false;
    rc->usable_for_topology = false;
    rc->assets_checked = false;
    rc->assets_resolved = false;

    if (ic->rating_constraint_count && !ic->rating_constraints)
      return COPPER_INTENT_RESOLVE_ERR_ARGUMENT;

    DesignPartQuery query;
    memset(&query, 0, sizeof(query));
    query.part_id = ic->part_id;
    query.kind = kind_from_string(ic->kind);
    query.manufacturer = ic->manufacturer;
    query.mpn = ic->mpn;
    query.package = ic->package;
    query.symbol_id = ic->symbol_id;
    query.footprint_id = ic->footprint_id;
    query.model_id = ic->model_id;
    query.text = ic->search_text ? ic->search_text : ic->description;

    DesignRatingRequirement *rating_queries = NULL;
    if (ic->rating_constraint_count) {
      rating_queries = (DesignRatingRequirement *)arena_alloc_array(
          arena, sizeof(*rating_queries), ic->rating_constraint_count);
      if (!rating_queries)
        return COPPER_INTENT_RESOLVE_ERR_MEMORY;
      for (size_t ri = 0; ri < ic->rating_constraint_count; ++ri) {
        rating_queries[ri].name = ic->rating_constraints[ri].name;
        rating_queries[ri].bound = ic->rating_constraints[ri].bound;
        rating_queries[ri].unit = ic->rating_constraints[ri].unit;
        rating_queries[ri].minimum_value =
            ic->rating_constraints[ri].minimum_value;
        rating_queries[ri].maximum_value =
            ic->rating_constraints[ri].maximum_value;
        rating_queries[ri].required = ic->rating_constraints[ri].required;
      }
    }

    query.ratings = rating_queries;
    query.rating_count = ic->rating_constraint_count;
    query.require_symbol = options->require_symbol;
    query.require_footprint = options->require_footprint;
    query.require_model = options->require_model;
    query.require_verified_identity =
        options->require_verified_identity || ic->require_verified_identity;

    rc->part_status =
        design_resolve_part(arena, options->catalogues,
                            options->catalogue_count, &query, &rc->part_result);
    if (rc->part_status != DESIGN_RESOLVE_OK) {
      all_parts = false;
      if (options->check_kicad_assets) {
        all_assets_resolved = false;
        all_asset_checks_performed = false;
      }
      CopperIntentResolveIssueCode code =
          rc->part_status == DESIGN_RESOLVE_NOT_FOUND
              ? COPPER_INTENT_ISSUE_PART_NOT_FOUND
          : rc->part_status == DESIGN_RESOLVE_AMBIGUOUS
              ? COPPER_INTENT_ISSUE_PART_AMBIGUOUS
              : COPPER_INTENT_ISSUE_PART_INCOMPLETE;
      const char *message =
          rc->part_status == DESIGN_RESOLVE_NOT_FOUND
              ? "no catalogue part matches this component intent"
          : rc->part_status == DESIGN_RESOLVE_AMBIGUOUS
              ? "multiple catalogue candidates tie; an explicit choice is "
                "required"
              : "best catalogue candidate lacks one or more required "
                "capabilities";
      (void)add_issue(out, code, ic->reference, NULL, NULL, message);
      continue;
    }

    rc->selected = rc->part_result.best;
    if (!rc->selected || !rc->selected->part) {
      all_parts = false;
      (void)add_issue(out, COPPER_INTENT_ISSUE_PART_INCOMPLETE,
                      ic->reference, NULL, NULL,
                      "catalogue resolution returned success without a usable PartRecord");
      if (options->check_kicad_assets) {
        all_assets_resolved = false;
        all_asset_checks_performed = false;
      }
      continue;
    }

    const PartRecord *part = rc->selected->part;
    rc->logical_pin_inventory_complete =
        part_pin_inventory_complete(part);
    rc->footprint_pad_mapping_complete =
        part_footprint_pad_mapping_complete(part);
    rc->pin_map_complete = rc->logical_pin_inventory_complete &&
                           rc->footprint_pad_mapping_complete;
    rc->usable_for_topology = rc->pin_map_complete;

    if (!rc->logical_pin_inventory_complete) {
      all_parts = false;
      rc->usable_for_topology = false;
      (void)add_issue(out, COPPER_INTENT_ISSUE_PIN_MAP_INCOMPLETE,
                      ic->reference, NULL, NULL,
                      "resolved catalogue part has no complete, unique logical symbol-pin inventory");
    } else if (!rc->footprint_pad_mapping_complete) {
      all_parts = false;
      rc->usable_for_topology = false;
      (void)add_issue(out, COPPER_INTENT_ISSUE_PIN_MAP_INCOMPLETE,
                      ic->reference, NULL, NULL,
                      "one or more logical symbol pins have no explicit footprint-pad mapping");
    }

    if (options->check_kicad_assets) {
      KicadAssetError asset_error;
      rc->assets_checked = true;
      rc->asset_status = kicad_part_asset_resolve(
          arena, part, options->asset_roots, &rc->assets, &asset_error);
      rc->assets_resolved =
          rc->asset_status == KICAD_ASSET_OK &&
          rc->assets.explicit_mapping_valid;

      if (!rc->assets_resolved) {
        all_assets_resolved = false;
        (void)add_issue(
            out, COPPER_INTENT_ISSUE_ASSET_UNAVAILABLE, ic->reference,
            NULL, NULL,
            rc->assets.message
                ? rc->assets.message
                : "KiCad symbol/footprint assets or their explicit pin-to-pad mapping could not be verified.");
      }
    }

  }

  for (size_t i = 0; i < intent->connection_count; ++i) {
    const CopperIntentConnection *conn = &intent->connections[i];
    bool valid = true;

    if (!conn->reference || !conn->pin || !conn->net) {
      all_connections = false;
      (void)add_issue(out, COPPER_INTENT_ISSUE_UNKNOWN_REFERENCE,
                      conn->reference, conn->pin, conn->net,
                      "connection is missing a required reference, pin, or net field");
      continue;
    }

    size_t ci = find_intent_component(intent, conn->reference);
    if (ci == SIZE_MAX) {
      all_connections = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_UNKNOWN_REFERENCE, conn->reference,
          conn->pin, conn->net,
          "Connection references a component that does not exist in the design "
          "intent.");
      continue;
    }

    if (intent_connection_is_duplicate(intent, i)) {
      valid = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_DUPLICATE_PIN_ASSIGNMENT, conn->reference,
          conn->pin, conn->net,
          "The same component pin is assigned by more than one connection.");
    }

    if (!net_exists(intent, conn->net)) {
      valid = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_UNKNOWN_NET, conn->reference, conn->pin,
          conn->net,
          "Connection references a net that does not exist in the design "
          "intent.");
    }

    const CopperIntentResolvedComponent *rc = &out->components[ci];
    if (!rc->selected || !rc->selected->part ||
        rc->selected->part->pin_count == 0u || !rc->selected->part->pins) {
      valid = false;
      (void)add_issue(out, COPPER_INTENT_ISSUE_PIN_MAP_UNAVAILABLE,
                      conn->reference, conn->pin, conn->net,
                      "Cannot validate this connection because the component "
                      "has no resolved "
                      "catalogue pin inventory.");
    } else if (!part_has_pin(rc->selected->part, conn->pin)) {
      valid = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_UNKNOWN_PIN, conn->reference, conn->pin,
          conn->net,
          "Connection references a pin that is absent from the resolved "
          "catalogue part.");
    }

    if (!valid) {
      all_connections = false;
      out->components[ci].usable_for_topology = false;
    }
  }

  for (size_t i = 0; i < intent->no_connect_count; ++i) {
    const CopperIntentNoConnect *nc = &intent->no_connects[i];
    bool valid = true;

    if (!nc->reference || !nc->pin) {
      all_no_connects = false;
      (void)add_issue(out, COPPER_INTENT_ISSUE_NO_CONNECT_UNKNOWN_REFERENCE,
                      nc->reference, nc->pin, NULL,
                      "no-connect declaration is missing a required component reference or pin number");
      continue;
    }

    size_t ci = find_intent_component(intent, nc->reference);
    if (ci == SIZE_MAX) {
      all_no_connects = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_NO_CONNECT_UNKNOWN_REFERENCE, nc->reference,
          nc->pin, NULL,
          "No-connect declaration references a component that does not exist "
          "in the design intent.");
      continue;
    }

    if (intent_pin_is_connected(intent, nc->reference, nc->pin)) {
      valid = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_NO_CONNECT_CONNECTION_CONFLICT,
          nc->reference, nc->pin, NULL,
          "This pin is assigned to a net and cannot simultaneously be "
          "declared no-connect.");
    }

    if (intent_no_connect_is_duplicate(intent, i)) {
      valid = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_NO_CONNECT_DUPLICATE, nc->reference, nc->pin,
          NULL,
          "The same component pin is declared no-connect more than once.");
    }

    const CopperIntentResolvedComponent *rc = &out->components[ci];
    if (!rc->selected || !rc->selected->part ||
        rc->selected->part->pin_count == 0u || !rc->selected->part->pins) {
      valid = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_NO_CONNECT_PIN_MAP_UNAVAILABLE,
          nc->reference, nc->pin, NULL,
          "Cannot validate this no-connect declaration because the component "
          "has no resolved catalogue pin inventory.");
    } else if (!part_has_pin(rc->selected->part, nc->pin)) {
      valid = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_NO_CONNECT_UNKNOWN_PIN, nc->reference,
          nc->pin, NULL,
          "No-connect declaration references a pin that is absent from the "
          "resolved catalogue part.");
    }

    if (!valid) {
      all_no_connects = false;
      out->components[ci].usable_for_topology = false;
    }
  }

  out->all_parts_resolved = all_parts;
  out->all_connections_resolved = all_connections;
  out->all_no_connects_resolved = all_no_connects;

  out->all_assets_checked =
      options->check_kicad_assets && all_asset_checks_performed;
  out->all_assets_resolved =
      options->check_kicad_assets && all_assets_resolved &&
      out->all_assets_checked;

  out->dfm_profile_assumed = intent->dfm.defaulted_fields != 0u;
  out->dfm_profile_applicable = intent->dfm.profile_capabilities_applicable;
  out->dfm_rules_applied = intent->dfm.fabrication_rules_applied;

  /* Logical topology readiness is independent from physical KiCad asset
   * verification. The latter is tracked separately and gates PCB readiness. */
  out->usable_for_topology =
      all_parts && all_connections && all_no_connects &&
      out->dropped_issue_count == 0u;

  bool resolution_complete =
      out->usable_for_topology &&
      (!options->check_kicad_assets || out->all_assets_resolved);

  if (!resolution_complete) {
    out->status = out->component_count == 0u
                      ? COPPER_INTENT_RESOLVE_NOT_FOUND
                      : COPPER_INTENT_RESOLVE_PARTIAL;
  } else {
    out->status = COPPER_INTENT_RESOLVE_OK;
  }

  if (out->dfm_profile_assumed) {
    (void)add_issue(
        out, COPPER_INTENT_ISSUE_DFM_DEFAULTED, NULL, NULL, NULL,
        "DFM constraints include defaults from the named fabrication profile; "
        "verify the selected fabricator and stackup before release");
  }
  if (!out->dfm_rules_applied) {
    (void)add_issue(out, COPPER_INTENT_ISSUE_DFM_RULES_NOT_LOADED, NULL, NULL,
                    NULL,
                    "fabrication profile metadata is present but the versioned "
                    "rule data has not been loaded and applied");
  }
  if (!out->dfm_profile_applicable) {
    (void)add_issue(
        out, COPPER_INTENT_ISSUE_DFM_PROFILE_UNVERIFIED, NULL, NULL, NULL,
        "the default JLCPCB rigid-FR4 capability data does not apply to the "
        "requested fabricator, board type, or material");
  }

  /* DFM notices are informational for logical topology. If diagnostics were
   * dropped, however, callers must not receive an apparently clean result. */
  if (out->dropped_issue_count != 0u &&
      out->status == COPPER_INTENT_RESOLVE_OK)
    out->status = COPPER_INTENT_RESOLVE_PARTIAL;

  return out->status;
}
