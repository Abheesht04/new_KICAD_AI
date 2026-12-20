#include "intent_resolver.h"
#include "filesystem.h"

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

static bool
resolved_component_has_pin(const CopperIntentResolvedComponent *component,
                           const char *pin_number) {
  if (!component || !pin_number || pin_number[0] == '\0')
    return false;

  /*
   * Prefer the effective KiCad pin inventory when available.
   */
  if (component->pin_inventory_from_kicad && component->resolved_pins) {
    for (size_t i = 0; i < component->resolved_pin_count; ++i) {
      const CopperResolvedPin *pin = &component->resolved_pins[i];

      if (pin->number && strcmp(pin->number, pin_number) == 0)
        return true;
    }

    return false;
  }

  /*
   * Legacy catalogue-only fallback.
   */
  return component->selected && component->selected->part &&
         part_has_pin(component->selected->part, pin_number);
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

static bool effective_symbol_pin_identity_equal(const KicadSymbolPin *a,
                                                const KicadSymbolPin *b) {
  return a && b && a->number && b->number &&
         strcmp(a->number, b->number) == 0 && a->unit == b->unit &&
         a->body_style == b->body_style;
}

/*
 * Find mappings which apply to this exact effective symbol-pin identity.
 *
 * An omitted unit/body-style selector is a wildcard. Multiple matches
 * are ambiguous and must not be resolved by taking the first record.
 */
static size_t
count_part_pin_maps_for_effective_pin(const PartRecord *part,
                                      const KicadSymbolPin *pin,
                                      const PartPinMap **out_map) {
  size_t count = 0u;

  if (out_map)
    *out_map = NULL;

  if (!part || !part->pins || !pin || !pin->number)
    return 0u;

  for (size_t i = 0; i < part->pin_count; ++i) {
    const PartPinMap *map = &part->pins[i];

    if (!map->symbol_pin || strcmp(map->symbol_pin, pin->number) != 0)
      continue;

    if (map->has_symbol_unit && map->symbol_unit != pin->unit)
      continue;

    if (map->has_body_style && map->body_style != pin->body_style)
      continue;

    ++count;

    if (count == 1u && out_map)
      *out_map = map;
  }

  if (count != 1u && out_map)
    *out_map = NULL;

  return count;
}

/*
 * Counts mappings using the same pin number, regardless of unit/style.
 * Used to detect declarations that cannot be safely applied to a
 * particular effective pin identity.
 */
static size_t count_part_pin_maps_for_number(const PartRecord *part,
                                             const char *number) {
  size_t count = 0u;

  if (!part || !part->pins || !number)
    return 0u;

  for (size_t i = 0; i < part->pin_count; ++i) {
    if (part->pins[i].symbol_pin &&
        strcmp(part->pins[i].symbol_pin, number) == 0)
      ++count;
  }

  return count;
}

/*
 * Pin electrical specifications are qualified by the complete
 * effective identity: number, unit and body_style.
 *
 * A duplicate specification is treated as ambiguous. We do not
 * silently select whichever record happens to appear first.
 */
static const PartPinElectricalSpec *
find_part_pin_electrical_spec(const PartRecord *part,
                              const KicadSymbolPin *pin) {
  const PartPinElectricalSpec *found = NULL;
  size_t count = 0u;

  if (!part || !part->pin_specs || !pin || !pin->number)
    return NULL;

  for (size_t i = 0; i < part->pin_spec_count; ++i) {
    const PartPinElectricalSpec *spec = &part->pin_specs[i];

    if (!spec->symbol_pin || strcmp(spec->symbol_pin, pin->number) != 0 ||
        spec->symbol_unit != pin->unit || spec->body_style != pin->body_style)
      continue;

    found = spec;
    ++count;
  }

  return count == 1u ? found : NULL;
}

/*
 * Construct Copper's runtime pin inventory from the selected effective
 * KiCad symbol and selected footprint.
 *
 * Important:
 * - KiCad defines the actual effective logical symbol-pin inventory.
 * - The footprint defines which physical pads actually exist.
 * - Catalogue mappings are checked against both.
 * - Number-to-number matching remains explicitly unverified.
 *
 * Returns false only for invalid arguments or allocation failure.
 * An unavailable/incomplete asset inventory is a normal incomplete
 * resolution, not an allocation failure.
 */
static bool build_resolved_pin_inventory(Arena *arena, const PartRecord *part,
                                         const KicadPartAssetResolution *assets,
                                         CopperIntentResolvedComponent *out) {
  if (!arena || !part || !assets || !out)
    return false;

  out->resolved_pins = NULL;
  out->resolved_pin_count = 0u;
  out->pin_inventory_from_kicad = false;
  out->pin_pad_candidates_complete = false;

  if (!assets->symbol_found)
    return true;

  if (!assets->effective_symbol_pin_inventory_complete ||
      !assets->effective_symbol_pins)
    return true;

  if (assets->effective_symbol_pin_count == 0u) {
    out->pin_inventory_from_kicad = true;
    out->logical_pin_inventory_complete = false;
    out->pin_pad_candidates_complete = false;
    out->footprint_pad_mapping_complete = false;
    out->pin_map_complete = false;
    out->usable_for_topology = false;
    return true;
  }

  size_t count = assets->effective_symbol_pin_count;

  CopperResolvedPin *pins =
      (CopperResolvedPin *)arena_alloc_array(arena, sizeof(*pins), count);

  if (!pins)
    return false;

  memset(pins, 0, sizeof(*pins) * count);

  bool logical_inventory_complete = true;
  bool all_pad_candidates_complete = true;
  bool all_mappings_asset_verified = true;

  for (size_t i = 0; i < count; ++i) {
    const KicadSymbolPin *source = &assets->effective_symbol_pins[i];

    CopperResolvedPin *target = &pins[i];

    target->number = source->number;
    target->name = source->name;
    target->electrical_type = source->electrical_type;

    target->has_symbol_unit = true;
    target->symbol_unit = source->unit;

    target->has_body_style = true;
    target->body_style = source->body_style;

    target->electrical_spec = find_part_pin_electrical_spec(part, source);

    target->mapping_state = COPPER_RESOLVED_PIN_MAP_UNRESOLVED;

    /*
     * A numbered symbol pin is required for electrical
     * connectivity and footprint mapping.
     */
    if (!source->number || source->number[0] == '\0') {
      logical_inventory_complete = false;
      all_pad_candidates_complete = false;
      all_mappings_asset_verified = false;
      continue;
    }

    /*
     * Detect duplicate effective identities.
     *
     * Same pin number in different units/styles is allowed.
     * The complete identity must be unique.
     */
    bool duplicate_identity = false;

    for (size_t previous = 0; previous < i; ++previous) {
      if (effective_symbol_pin_identity_equal(
              source, &assets->effective_symbol_pins[previous])) {
        duplicate_identity = true;
        break;
      }
    }

    if (duplicate_identity) {
      target->mapping_state = COPPER_RESOLVED_PIN_MAP_AMBIGUOUS;

      logical_inventory_complete = false;
      all_pad_candidates_complete = false;
      all_mappings_asset_verified = false;
      continue;
    }

    const PartPinMap *map = NULL;

    size_t matching_maps =
        count_part_pin_maps_for_effective_pin(part, source, &map);

    size_t same_number_maps =
        count_part_pin_maps_for_number(part, source->number);

    /*
     * Case 1: an explicit catalogue mapping applies to this
     * exact effective symbol-pin identity.
     */
    if (matching_maps > 1u) {
      target->mapping_state = COPPER_RESOLVED_PIN_MAP_AMBIGUOUS;
    } else if (matching_maps == 1u && map) {
      if (!map->terminal || map->terminal[0] == '\0' || !map->footprint_pad ||
          map->footprint_pad[0] == '\0') {
        target->mapping_state = COPPER_RESOLVED_PIN_MAP_INVALID;
      } else {
        target->footprint_pad = map->footprint_pad;

        if (!assets->footprint_found || !assets->footprint) {
          target->mapping_state = COPPER_RESOLVED_PIN_MAP_UNRESOLVED;
        } else if (!kicad_footprint_has_pad(assets->footprint,
                                            map->footprint_pad)) {
          target->mapping_state = COPPER_RESOLVED_PIN_MAP_MISSING_PAD;
        } else if (assets->explicit_mapping_valid &&
                   assets->pin_map_resolution == KICAD_PIN_MAP_EXPLICIT_VALID) {
          target->mapping_state = COPPER_RESOLVED_PIN_MAP_ASSET_VERIFIED;
        } else if (assets->pin_map_resolution == KICAD_PIN_MAP_AMBIGUOUS) {
          target->mapping_state = COPPER_RESOLVED_PIN_MAP_AMBIGUOUS;
        } else if (assets->pin_map_resolution ==
                   KICAD_PIN_MAP_EXPLICIT_INVALID) {
          target->mapping_state = COPPER_RESOLVED_PIN_MAP_INVALID;
        } else {
          /*
           * The mapping exists and its pad is present,
           * but the complete explicit mapping was not
           * verified by the asset resolver.
           */
          target->mapping_state = COPPER_RESOLVED_PIN_MAP_UNRESOLVED;
        }
      }

      /*
       * Case 2: a mapping with this pin number exists, but its
       * selectors do not identify this exact effective pin.
       * Do not guess which mapping was intended.
       */
    } else if (same_number_maps > 0u) {
      target->mapping_state = COPPER_RESOLVED_PIN_MAP_AMBIGUOUS;

      /*
       * Case 3: no explicit mapping exists for this pin.
       *
       * Same-number matching is only a candidate. It is not
       * a verified physical component pinout.
       */
    } else if (assets->footprint_found && assets->footprint) {
      if (kicad_footprint_has_pad(assets->footprint, source->number)) {
        target->footprint_pad = source->number;

        target->mapping_state = COPPER_RESOLVED_PIN_MAP_NUMBER_MATCH_UNVERIFIED;
      } else {
        target->mapping_state = COPPER_RESOLVED_PIN_MAP_MISSING_PAD;
      }
    } else {
      target->mapping_state = COPPER_RESOLVED_PIN_MAP_UNRESOLVED;
    }

    /*
     * Candidate coverage and verified mapping coverage
     * are separate properties.
     */
    if (target->mapping_state != COPPER_RESOLVED_PIN_MAP_ASSET_VERIFIED &&
        target->mapping_state !=
            COPPER_RESOLVED_PIN_MAP_NUMBER_MATCH_UNVERIFIED) {
      all_pad_candidates_complete = false;
    }

    if (target->mapping_state != COPPER_RESOLVED_PIN_MAP_ASSET_VERIFIED) {
      all_mappings_asset_verified = false;
    }
  }

  out->resolved_pins = pins;
  out->resolved_pin_count = count;
  out->pin_inventory_from_kicad = true;

  out->logical_pin_inventory_complete = logical_inventory_complete;

  out->pin_pad_candidates_complete = all_pad_candidates_complete;

  /*
   * This flag is deliberately strict: every effective symbol
   * pin must have a mapping verified against the KiCad assets.
   */
  out->footprint_pad_mapping_complete = all_mappings_asset_verified;

  out->pin_map_complete =
      logical_inventory_complete && all_mappings_asset_verified;

  /*
   * Logical topology does not require a physical footprint pad
   * mapping. Physical board generation has its own stricter gate.
   */
  out->usable_for_topology = logical_inventory_complete;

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
    /* A description is descriptive metadata, not an additional identity filter
     * when the intent already pins an exact catalogue part ID. Search text
     * remains an explicit filter; legacy description-based discovery is kept
     * only for intents that do not provide part_id. */
    query.text = ic->search_text != NULL
                     ? ic->search_text
                     : (ic->part_id == NULL ? ic->description : NULL);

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
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_PART_INCOMPLETE, ic->reference, NULL, NULL,
          "catalogue resolution returned success without a usable PartRecord");
      if (options->check_kicad_assets) {
        all_assets_resolved = false;
        all_asset_checks_performed = false;
      }
      continue;
    }

    const PartRecord *part = rc->selected->part;

    /*
     * Catalogue-only fallback.
     *
     * When KiCad asset inspection is disabled or unavailable,
     * preserve the existing explicit catalogue inventory.
     */
    rc->logical_pin_inventory_complete = part_pin_inventory_complete(part);

    rc->footprint_pad_mapping_complete =
        part_footprint_pad_mapping_complete(part);

    rc->pin_map_complete = rc->logical_pin_inventory_complete &&
                           rc->footprint_pad_mapping_complete;

    rc->usable_for_topology = rc->logical_pin_inventory_complete;

    if (options->check_kicad_assets) {
      KicadAssetError asset_error;

      rc->assets_checked = true;

      rc->asset_status = kicad_part_asset_resolve(
          arena, part, options->asset_roots, &rc->assets, &asset_error);

      if (rc->asset_status == KICAD_ASSET_ERR_MEMORY)
        return COPPER_INTENT_RESOLVE_ERR_MEMORY;

      rc->assets_resolved = rc->asset_status == KICAD_ASSET_OK &&
                            rc->assets.explicit_mapping_valid;

      /*
       * Construct the effective runtime inventory from the
       * actual selected KiCad symbol and footprint.
       *
       * The helper deliberately preserves unverified candidates
       * rather than upgrading them to verified mappings.
       */
      if (!build_resolved_pin_inventory(arena, part, &rc->assets, rc)) {
        return COPPER_INTENT_RESOLVE_ERR_MEMORY;
      }

      /*
       * Preserve existing CAD source-hash verification.
       */
      if (rc->assets_resolved && part->source_record) {
        const char *keys[] = {"symbol_sha256", "footprint_sha256"};

        const char *paths[] = {rc->assets.symbol_path,
                               rc->assets.footprint_path};

        for (size_t hash_index = 0; hash_index < 2u; ++hash_index) {
          const IRNode *expected = ir_child_at(
              ir_list_find(part->source_record, keys[hash_index]), 1);

          if (!expected)
            continue;

          char actual[FS_SHA256_HEX_SIZE];

          if (expected->kind != IR_NODE_STRING || !paths[hash_index] ||
              fs_sha256_file_hex(paths[hash_index], actual) != FS_OK ||
              strcmp(expected->text, actual) != 0) {
            rc->assets_resolved = false;
            rc->usable_for_topology = false;
            all_parts = false;

            rc->assets.message = "Discovered CAD source hash changed; "
                                 "refresh/review catalogue before build.";

            break;
          }
        }
      }

      if (!rc->assets_resolved) {
        all_assets_resolved = false;

        (void)add_issue(out, COPPER_INTENT_ISSUE_ASSET_UNAVAILABLE,
                        ic->reference, NULL, NULL,
                        rc->assets.message
                            ? rc->assets.message
                            : "KiCad symbol/footprint assets or their explicit "
                              "pin-to-pad mapping could not be verified.");
      }
    }

    /*
     * Logical pin inventory is the gate for electrical topology.
     * Physical footprint mapping is a separate readiness condition.
     */
    if (!rc->logical_pin_inventory_complete) {
      all_parts = false;
      rc->usable_for_topology = false;

      (void)add_issue(out, COPPER_INTENT_ISSUE_PIN_MAP_INCOMPLETE,
                      ic->reference, NULL, NULL,
                      "No complete, unique effective logical symbol-pin "
                      "inventory could be resolved.");

    } else if (!rc->footprint_pad_mapping_complete) {
      /*
       * This is an engineering warning, not a reason to discard
       * an otherwise usable logical electrical topology.
       */
      (void)add_issue(out, COPPER_INTENT_ISSUE_PIN_MAP_INCOMPLETE,
                      ic->reference, NULL, NULL,
                      rc->pin_pad_candidates_complete
                          ? "Physical pad candidates exist, but one or more "
                            "pin-to-pad mappings remain unverified."
                          : "One or more effective symbol pins have no "
                            "confirmed physical footprint-pad candidate.");
    }
  }

  for (size_t i = 0; i < intent->connection_count; ++i) {
    const CopperIntentConnection *conn = &intent->connections[i];
    bool valid = true;

    if (!conn->reference || !conn->pin || !conn->net) {
      all_connections = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_UNKNOWN_REFERENCE, conn->reference,
          conn->pin, conn->net,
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
        ((!rc->pin_inventory_from_kicad || !rc->resolved_pins) &&
         (!rc->selected->part->pins || rc->selected->part->pin_count == 0u))) {
      valid = false;
      (void)add_issue(out, COPPER_INTENT_ISSUE_PIN_MAP_UNAVAILABLE,
                      conn->reference, conn->pin, conn->net,
                      "Cannot validate this connection because the component "
                      "has no resolved catalogue pin inventory.");
    } else if (!resolved_component_has_pin(rc, conn->pin)) {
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
                      "no-connect declaration is missing a required component "
                      "reference or pin number");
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
        ((!rc->pin_inventory_from_kicad || !rc->resolved_pins) &&
         (!rc->selected->part->pins || rc->selected->part->pin_count == 0u))) {
      valid = false;
      (void)add_issue(
          out, COPPER_INTENT_ISSUE_NO_CONNECT_PIN_MAP_UNAVAILABLE,
          nc->reference, nc->pin, NULL,
          "Cannot validate this no-connect declaration because the component "
          "has no resolved catalogue pin inventory.");
    } else if (!resolved_component_has_pin(rc, nc->pin)) {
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
  out->all_assets_resolved = options->check_kicad_assets &&
                             all_assets_resolved && out->all_assets_checked;

  out->dfm_profile_assumed = intent->dfm.defaulted_fields != 0u;
  out->dfm_profile_applicable = intent->dfm.profile_capabilities_applicable;
  out->dfm_rules_applied = intent->dfm.fabrication_rules_applied;

  /* Logical topology readiness is independent from physical KiCad asset
   * verification. The latter is tracked separately and gates PCB readiness.
   */
  out->usable_for_topology = all_parts && all_connections && all_no_connects &&
                             out->dropped_issue_count == 0u;

  bool resolution_complete =
      out->usable_for_topology &&
      (!options->check_kicad_assets || out->all_assets_resolved);

  if (!resolution_complete) {
    out->status = out->component_count == 0u ? COPPER_INTENT_RESOLVE_NOT_FOUND
                                             : COPPER_INTENT_RESOLVE_PARTIAL;
  } else {
    out->status = COPPER_INTENT_RESOLVE_OK;
  }

  if (out->dfm_profile_assumed) {
    (void)add_issue(
        out, COPPER_INTENT_ISSUE_DFM_DEFAULTED, NULL, NULL, NULL,
        "DFM constraints include defaults from the named fabrication "
        "profile; "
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
  if (out->dropped_issue_count != 0u && out->status == COPPER_INTENT_RESOLVE_OK)
    out->status = COPPER_INTENT_RESOLVE_PARTIAL;

  return out->status;
}
