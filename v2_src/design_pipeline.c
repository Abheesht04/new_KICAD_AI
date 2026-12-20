#include "design_pipeline.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PIPELINE_ISSUE_CAPACITY_BASE 32u
#define PIPELINE_TEXT_CAPACITY 65536u

typedef enum PipelineDimension {
  PIPE_DIM_INVALID = 0,
  PIPE_DIM_RESISTANCE,
  PIPE_DIM_CAPACITANCE,
  PIPE_DIM_INDUCTANCE,
  PIPE_DIM_VOLTAGE,
  PIPE_DIM_CURRENT
} PipelineDimension;

static bool text_equal_ci(const char *a, const char *b) {
  if (a == NULL || b == NULL)
    return false;
  while (*a != '\0' && *b != '\0') {
    unsigned char x = (unsigned char)*a++;
    unsigned char y = (unsigned char)*b++;
    if (x >= 'A' && x <= 'Z')
      x = (unsigned char)(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z')
      y = (unsigned char)(y - 'A' + 'a');
    if (x != y)
      return false;
  }
  return *a == '\0' && *b == '\0';
}

static const char *skip_space(const char *s) {
  while (s != NULL && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n'))
    ++s;
  return s;
}

static bool suffix_matches(const char *suffix, PipelineDimension dimension) {
  if (suffix == NULL || suffix[0] == '\0')
    return true;
  switch (dimension) {
  case PIPE_DIM_RESISTANCE:
    return text_equal_ci(suffix, "ohm") || text_equal_ci(suffix, "ohms") ||
           strcmp(suffix, "\xCE\xA9") == 0;
  case PIPE_DIM_CAPACITANCE:
    return text_equal_ci(suffix, "f") || text_equal_ci(suffix, "farad") ||
           text_equal_ci(suffix, "farads");
  case PIPE_DIM_INDUCTANCE:
    return text_equal_ci(suffix, "h") || text_equal_ci(suffix, "henry") ||
           text_equal_ci(suffix, "henries");
  case PIPE_DIM_VOLTAGE:
    return text_equal_ci(suffix, "v") || text_equal_ci(suffix, "volt") ||
           text_equal_ci(suffix, "volts");
  case PIPE_DIM_CURRENT:
    return text_equal_ci(suffix, "a") || text_equal_ci(suffix, "amp") ||
           text_equal_ci(suffix, "amps") || text_equal_ci(suffix, "ampere") ||
           text_equal_ci(suffix, "amperes");
  default:
    return false;
  }
}

/* Parse compact engineering notation without locale-dependent unit guessing.
 * Examples: 1k, 1.5kOhm, 4.7uF, 10nH, 5V, 250mA. */
static bool parse_engineering_value(const char *text,
                                    PipelineDimension dimension,
                                    double *out_si) {
  char *end = NULL;
  double value;
  double multiplier = 1.0;
  const char *suffix;
  const char *s = skip_space(text);
  if (s == NULL || s[0] == '\0' || out_si == NULL ||
      dimension == PIPE_DIM_INVALID)
    return false;
  errno = 0;
  value = strtod(s, &end);
  if (end == s || errno == ERANGE || !isfinite(value))
    return false;
  suffix = skip_space(end);

  if (suffix[0] != '\0') {
    if (suffix[0] == 'm' || suffix[0] == 'M' || suffix[0] == 'k' ||
        suffix[0] == 'K' || suffix[0] == 'u' || suffix[0] == 'U' ||
        suffix[0] == 'n' || suffix[0] == 'N' || suffix[0] == 'p' ||
        suffix[0] == 'P' || suffix[0] == '\xC2') {
      if ((suffix[0] == 'm' || suffix[0] == 'M') && strlen(suffix) >= 3u &&
          (suffix[1] == 'e' || suffix[1] == 'E') &&
          (suffix[2] == 'g' || suffix[2] == 'G')) {
        multiplier = 1.0e6;
        suffix += 3;
      } else if (suffix[0] == 'M') {
        multiplier = 1.0e6;
        ++suffix;
      } else if (suffix[0] == 'k' || suffix[0] == 'K') {
        multiplier = 1.0e3;
        ++suffix;
      } else if (suffix[0] == 'm') {
        multiplier = 1.0e-3;
        ++suffix;
      } else if (suffix[0] == 'u' || suffix[0] == 'U') {
        multiplier = 1.0e-6;
        ++suffix;
      } else if (suffix[0] == 'n' || suffix[0] == 'N') {
        multiplier = 1.0e-9;
        ++suffix;
      } else if (suffix[0] == 'p' || suffix[0] == 'P') {
        multiplier = 1.0e-12;
        ++suffix;
      } else if (suffix[0] == '\xC2' &&
                 (unsigned char)suffix[1] == 0xB5u) { /* UTF-8 micro sign */
        multiplier = 1.0e-6;
        suffix += 2;
      }
      suffix = skip_space(suffix);
    }
  }
  if (!suffix_matches(suffix, dimension))
    return false;
  value *= multiplier;
  if (!isfinite(value))
    return false;
  *out_si = value;
  return true;
}

static PipelineDimension dimension_for_part(PartKind kind) {
  switch (kind) {
  case PART_KIND_RESISTOR:
    return PIPE_DIM_RESISTANCE;
  case PART_KIND_CAPACITOR:
    return PIPE_DIM_CAPACITANCE;
  case PART_KIND_INDUCTOR:
    return PIPE_DIM_INDUCTANCE;
  default:
    return PIPE_DIM_INVALID;
  }
}

static PipelineDimension dimension_for_element(CircuitElementKind kind) {
  switch (kind) {
  case CIRCUIT_RESISTOR:
    return PIPE_DIM_RESISTANCE;
  case CIRCUIT_CAPACITOR:
    return PIPE_DIM_CAPACITANCE;
  case CIRCUIT_INDUCTOR:
    return PIPE_DIM_INDUCTANCE;
  case CIRCUIT_VOLTAGE_SOURCE:
    return PIPE_DIM_VOLTAGE;
  case CIRCUIT_CURRENT_SOURCE:
    return PIPE_DIM_CURRENT;
  default:
    return PIPE_DIM_INVALID;
  }
}

static bool rating_value_si(const PartRecord *part, PartRatingName name,
                            double *out) {
  const PartRating *rating;
  double scale;
  if (part == NULL || out == NULL)
    return false;
  rating = part_record_find_rating(part, name, PART_BOUND_NOMINAL);
  if (rating == NULL)
    rating = part_record_find_rating(part, name, PART_BOUND_TYPICAL);
  if (rating == NULL)
    return false;
  switch (rating->unit) {
  case PART_UNIT_UOHM:
    scale = 1.0e-6;
    break;
  case PART_UNIT_PF:
    scale = 1.0e-12;
    break;
  case PART_UNIT_NH:
    scale = 1.0e-9;
    break;
  default:
    return false;
  }
  *out = (double)rating->value * scale;
  return isfinite(*out) && *out > 0.0;
}

static PartRatingName rating_for_kind(PartKind kind) {
  switch (kind) {
  case PART_KIND_RESISTOR:
    return PART_RATING_RESISTANCE;
  case PART_KIND_CAPACITOR:
    return PART_RATING_CAPACITANCE;
  case PART_KIND_INDUCTOR:
    return PART_RATING_INDUCTANCE;
  default:
    return PART_RATING_INVALID;
  }
}

static size_t element_required_pin_count(CircuitElementKind kind) {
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

static bool add_issue(CopperDesignPipelineResult *out,
                      CopperDesignPipelineIssueSeverity severity,
                      const char *code, const char *reference,
                      const char *message) {
  if (out == NULL || out->issues == NULL ||
      out->issue_count >= out->issue_capacity)
    return false;
  CopperDesignPipelineIssue *issue = &out->issues[out->issue_count++];
  issue->severity = severity;
  issue->code = code;
  issue->reference = reference;
  issue->message = message;
  return true;
}

static size_t intent_net_index(const CopperDesignIntent *intent,
                               const char *name) {
  if (intent == NULL || name == NULL)
    return SIZE_MAX;
  for (size_t i = 0; i < intent->net_count; ++i) {
    if (intent->nets[i].name != NULL && strcmp(intent->nets[i].name, name) == 0)
      return i;
  }
  return SIZE_MAX;
}

static const CopperDesignPipelineModelTemplate *
find_model_template(const CopperDesignPipelineOptions *options,
                    const CopperIntentComponent *component,
                    const char *resolved_model_id, bool *ambiguous) {
  const CopperDesignPipelineModelTemplate *match = NULL;
  if (ambiguous != NULL)
    *ambiguous = false;
  if (options == NULL || component == NULL)
    return NULL;
  /* An explicit intent model wins. Otherwise, use the model identifier
   * supplied by the resolved catalogue record. This keeps model selection
   * deterministic while avoiding a redundant model_id in every prompt. */
  const char *effective_model_id =
      component->model_id != NULL && component->model_id[0] != '\0'
          ? component->model_id
          : resolved_model_id;
  for (size_t i = 0; i < options->model_template_count; ++i) {
    const CopperDesignPipelineModelTemplate *candidate =
        &options->model_templates[i];
    bool ref_match = candidate->reference != NULL &&
                     component->reference != NULL &&
                     strcmp(candidate->reference, component->reference) == 0;
    bool id_match = candidate->model_id != NULL && effective_model_id != NULL &&
                    strcmp(candidate->model_id, effective_model_id) == 0;
    bool selectors_match =
        candidate->reference != NULL || candidate->model_id != NULL;
    bool both_match = (candidate->reference == NULL || ref_match) &&
                      (candidate->model_id == NULL || id_match);
    if (selectors_match && both_match && (ref_match || id_match)) {
      if (match != NULL) {
        if (ambiguous != NULL)
          *ambiguous = true;
        return NULL;
      }
      match = candidate;
    }
  }
  return match;
}

static const KicadSymbolPin *
find_effective_pin_for_map(const CopperIntentResolvedComponent *resolved,
                           const PartPinMap *map) {
  if (!resolved || !map || !map->symbol_pin || !resolved->assets_checked ||
      !resolved->assets.effective_symbol_pin_inventory_complete)
    return NULL;
  const KicadSymbolPin *match = NULL;
  size_t matches = 0u;
  for (size_t i = 0; i < resolved->assets.effective_symbol_pin_count; ++i) {
    const KicadSymbolPin *pin = &resolved->assets.effective_symbol_pins[i];
    if (!pin->number || strcmp(pin->number, map->symbol_pin) != 0)
      continue;
    if (map->has_symbol_unit && pin->unit != map->symbol_unit)
      continue;
    if (map->has_body_style && pin->body_style != map->body_style)
      continue;
    match = pin;
    ++matches;
  }
  return matches == 1u ? match : NULL;
}

static const PartPinElectricalSpec *
find_pipeline_pin_spec(const PartRecord *part, const PartPinMap *map,
                       const KicadSymbolPin *effective_pin) {
  if (!part || !map || !map->symbol_pin ||
      (part->pin_spec_count != 0u && !part->pin_specs))
    return NULL;
  const PartPinElectricalSpec *match = NULL;
  size_t matches = 0u;
  for (size_t i = 0; i < part->pin_spec_count; ++i) {
    const PartPinElectricalSpec *spec = &part->pin_specs[i];
    if (!spec->symbol_pin || strcmp(spec->symbol_pin, map->symbol_pin) != 0)
      continue;
    if (effective_pin) {
      if (spec->symbol_unit != effective_pin->unit ||
          spec->body_style != effective_pin->body_style)
        continue;
    } else {
      if (map->has_symbol_unit && spec->symbol_unit != map->symbol_unit)
        continue;
      if (map->has_body_style && spec->body_style != map->body_style)
        continue;
    }
    match = spec;
    ++matches;
  }
  return matches == 1u ? match : NULL;
}

static bool pipeline_same_text(const char *a, const char *b) {
  if (a == NULL || b == NULL)
    return a == b;
  return strcmp(a, b) == 0;
}

/*
 * Add one physical symbol pin to a component's topology inventory.
 * KiCad multi-unit symbols may describe the same physical pin in more
 * than one unit. The design-intent/topology interface identifies pins
 * by (reference, pin-number), so these records are collapsed only when
 * their physical pad and electrical type do not contradict each other.
 */
static bool pipeline_add_unique_pin_spec(
    CopperTopologyPinSpec *pins, size_t *pin_count, size_t capacity,
    const CopperTopologyPinSpec *candidate, bool *out_conflict) {
  if (out_conflict)
    *out_conflict = false;
  if (!pins || !pin_count || !candidate || !candidate->number)
    return false;

  for (size_t i = 0; i < *pin_count; ++i) {
    CopperTopologyPinSpec *existing = &pins[i];
    if (strcmp(existing->number, candidate->number) != 0)
      continue;

    if (existing->footprint_pad && candidate->footprint_pad &&
        !pipeline_same_text(existing->footprint_pad,
                            candidate->footprint_pad)) {
      if (out_conflict)
        *out_conflict = true;
      return false;
    }

    if (existing->electrical_type && candidate->electrical_type &&
        !pipeline_same_text(existing->electrical_type,
                            candidate->electrical_type)) {
      if (out_conflict)
        *out_conflict = true;
      return false;
    }

    if (existing->part_electrical_spec && candidate->part_electrical_spec &&
        existing->part_electrical_spec->role !=
            candidate->part_electrical_spec->role) {
      if (out_conflict)
        *out_conflict = true;
      return false;
    }

    if (!existing->name)
      existing->name = candidate->name;
    if (!existing->electrical_type)
      existing->electrical_type = candidate->electrical_type;
    if (!existing->footprint_pad)
      existing->footprint_pad = candidate->footprint_pad;
    if (!existing->part_electrical_spec)
      existing->part_electrical_spec = candidate->part_electrical_spec;

    /* Unit/body selectors are presentation identities, not separate
       physical terminals once identical pin numbers are collapsed. */
    if (existing->has_symbol_unit != candidate->has_symbol_unit ||
        (existing->has_symbol_unit &&
         existing->symbol_unit != candidate->symbol_unit)) {
      existing->has_symbol_unit = false;
      existing->symbol_unit = 0u;
    }
    if (existing->has_body_style != candidate->has_body_style ||
        (existing->has_body_style &&
         existing->body_style != candidate->body_style)) {
      existing->has_body_style = false;
      existing->body_style = 0u;
    }
    return true;
  }

  if (*pin_count >= capacity)
    return false;

  pins[(*pin_count)++] = *candidate;
  return true;
}

static bool build_topology(Arena *arena, const CopperDesignIntent *intent,
                           const CopperIntentResolution *resolution,
                           CopperDesignPipelineResult *out) {
  size_t terminal_capacity = 0u;
  if (intent->component_count != resolution->component_count)
    return false;

  for (size_t i = 0; i < resolution->component_count; ++i) {
    const CopperIntentResolvedComponent *resolved =
        &resolution->components[i];
    const PartRecord *part =
        resolved->selected ? resolved->selected->part : NULL;

    if (!part || !resolved->logical_pin_inventory_complete) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                "LOGICAL_PIN_INVENTORY_MISSING",
                intent->components[i].reference,
                "A resolved component needs a complete effective logical pin inventory before electrical topology can be built.");
      return false;
    }

    size_t raw_count =
        resolved->pin_inventory_from_kicad && resolved->resolved_pins
            ? resolved->resolved_pin_count
            : part->pin_count;

    if (raw_count == 0u ||
        (resolved->pin_inventory_from_kicad && !resolved->resolved_pins) ||
        (!resolved->pin_inventory_from_kicad &&
         (part->pin_count == 0u || !part->pins))) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                "LOGICAL_PIN_INVENTORY_EMPTY", intent->components[i].reference,
                "No usable pin records are available from the selected symbol or catalogue.");
      return false;
    }

    if (raw_count > SIZE_MAX - terminal_capacity)
      return false;
    terminal_capacity += raw_count;
  }

  if (terminal_capacity == 0u || intent->net_count == 0u) {
    add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "TOPOLOGY_INPUT_EMPTY", NULL,
              "Electrical topology requires component pin inventories and at least one declared net.");
    return false;
  }

  CopperTopologyStatus init_status = copper_topology_init(
      arena, intent->component_count, terminal_capacity, intent->net_count,
      intent->connection_count, &out->topology);
  if (init_status != COPPER_TOPOLOGY_OK) {
    add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "TOPOLOGY_ALLOCATE_FAILED",
              NULL, copper_topology_status_name(init_status));
    return false;
  }

  for (size_t i = 0; i < intent->component_count; ++i) {
    const CopperIntentComponent *ic = &intent->components[i];
    const CopperIntentResolvedComponent *resolved = &resolution->components[i];
    const PartRecord *part = resolved->selected->part;

    size_t raw_count =
        resolved->pin_inventory_from_kicad && resolved->resolved_pins
            ? resolved->resolved_pin_count
            : part->pin_count;

    CopperTopologyPinSpec *pins = (CopperTopologyPinSpec *)arena_alloc_array(
        arena, sizeof(*pins), raw_count);
    if (!pins)
      return false;
    memset(pins, 0, raw_count * sizeof(*pins));

    size_t pin_count = 0u;
    for (size_t pi = 0; pi < raw_count; ++pi) {
      CopperTopologyPinSpec candidate;
      memset(&candidate, 0, sizeof(candidate));

      if (resolved->pin_inventory_from_kicad && resolved->resolved_pins) {
        const CopperResolvedPin *source = &resolved->resolved_pins[pi];
        candidate.number = source->number;
        candidate.name = source->name;
        candidate.electrical_type = source->electrical_type;
        candidate.footprint_pad = source->footprint_pad;
        candidate.has_symbol_unit = source->has_symbol_unit;
        candidate.symbol_unit = source->symbol_unit;
        candidate.has_body_style = source->has_body_style;
        candidate.body_style = source->body_style;
        candidate.part_electrical_spec = source->electrical_spec;
      } else {
        const PartPinMap *map = &part->pins[pi];
        const KicadSymbolPin *symbol_pin =
            find_effective_pin_for_map(resolved, map);
        const PartPinElectricalSpec *pin_spec =
            find_pipeline_pin_spec(part, map, symbol_pin);

        candidate.number = map->symbol_pin;
        candidate.name = map->terminal;
        candidate.electrical_type =
            symbol_pin ? symbol_pin->electrical_type : NULL;
        candidate.footprint_pad = map->footprint_pad;
        candidate.has_symbol_unit = map->has_symbol_unit;
        candidate.symbol_unit = map->symbol_unit;
        candidate.has_body_style = map->has_body_style;
        candidate.body_style = map->body_style;
        if (symbol_pin) {
          candidate.has_symbol_unit = true;
          candidate.symbol_unit = symbol_pin->unit;
          candidate.has_body_style = true;
          candidate.body_style = symbol_pin->body_style;
        } else if (pin_spec) {
          candidate.has_symbol_unit = true;
          candidate.symbol_unit = pin_spec->symbol_unit;
          candidate.has_body_style = true;
          candidate.body_style = pin_spec->body_style;
        }
        candidate.part_electrical_spec = pin_spec;
      }

      if (!candidate.number || candidate.number[0] == '\0') {
        add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                  "TOPOLOGY_PIN_NUMBER_MISSING", ic->reference,
                  "An effective pin has no usable pin number.");
        return false;
      }

      bool conflict = false;
      if (!pipeline_add_unique_pin_spec(
              pins, &pin_count, raw_count, &candidate, &conflict)) {
        add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                  conflict ? "TOPOLOGY_PIN_IDENTITY_CONFLICT"
                           : "TOPOLOGY_PIN_INVENTORY_FAILED",
                  ic->reference,
                  conflict
                      ? "Repeated KiCad pin numbers disagree on physical pad or electrical role; topology cannot safely collapse them."
                      : "Could not add a resolved pin to the topology inventory.");
        return false;
      }
    }

    CopperTopologyComponentSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.uuid = ic->uuid;
    spec.reference = ic->reference;
    spec.value = ic->value;
    spec.part_id = part->id;
    spec.lib_id = resolved->assets.effective_symbol_id
                      ? resolved->assets.effective_symbol_id
                      : part->symbol_id;
    spec.footprint = resolved->assets.effective_footprint_id
                         ? resolved->assets.effective_footprint_id
                         : part->footprint_id;

    CopperTopologyStatus add_status = copper_topology_add_component(
        &out->topology, &spec, pins, pin_count, NULL);
    if (add_status != COPPER_TOPOLOGY_OK) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                "TOPOLOGY_COMPONENT_FAILED", ic->reference,
                copper_topology_status_name(add_status));
      return false;
    }
  }

  for (size_t i = 0; i < intent->net_count; ++i) {
    CopperTopologyNetSpec spec;
    memset(&spec, 0, sizeof(spec));
    spec.code = intent->nets[i].code;
    spec.name = intent->nets[i].name;
    spec.net_class = intent->nets[i].net_class;

    size_t net_index = SIZE_MAX;
    CopperTopologyStatus add_status =
        copper_topology_add_net(&out->topology, &spec, &net_index);
    if (add_status != COPPER_TOPOLOGY_OK) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "TOPOLOGY_NET_FAILED", NULL,
                copper_topology_status_name(add_status));
      return false;
    }

    CopperTopologyNet *topology_net = &out->topology.nets[net_index];
    const CopperIntentNet *intent_net = &intent->nets[i];
    topology_net->purpose = intent_net->purpose;
    topology_net->has_source = intent_net->has_source;
    topology_net->source_kind = intent_net->source_kind;
    topology_net->source_reference = intent_net->source_reference;
    topology_net->source_pin = intent_net->source_pin;
    topology_net->source_description = intent_net->source_description;
    topology_net->source_user_confirmed = intent_net->source_user_confirmed;
  }

  for (size_t i = 0; i < intent->connection_count; ++i) {
    const CopperIntentConnection *connection = &intent->connections[i];
    size_t net_index = intent_net_index(intent, connection->net);
    if (net_index == SIZE_MAX) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "UNKNOWN_NET",
                connection->reference,
                "Connection references an undeclared net.");
      return false;
    }
    CopperTopologyStatus connect_status = copper_topology_connect(
        &out->topology, connection->reference, connection->pin, net_index);
    if (connect_status != COPPER_TOPOLOGY_OK) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                "TOPOLOGY_CONNECTION_FAILED", connection->reference,
                copper_topology_status_name(connect_status));
      return false;
    }
  }

  for (size_t i = 0; i < intent->no_connect_count; ++i) {
    CopperTopologyStatus nc_status = copper_topology_mark_no_connect(
        &out->topology, intent->no_connects[i].reference,
        intent->no_connects[i].pin);
    if (nc_status != COPPER_TOPOLOGY_OK) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                "TOPOLOGY_NO_CONNECT_FAILED",
                intent->no_connects[i].reference,
                copper_topology_status_name(nc_status));
      return false;
    }
  }

  CopperTopologyStatus validate_status =
      copper_topology_validate(&out->topology);
  out->topology_available = true;
  out->topology_complete =
      validate_status == COPPER_TOPOLOGY_OK && out->topology.complete;
  if (!out->topology_complete) {
    add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "TOPOLOGY_INCOMPLETE", NULL,
              copper_topology_status_name(validate_status));
    return false;
  }
  return true;
}

static bool value_matches_catalogue(const PartRecord *part, double requested,
                                    PartRatingName rating_name) {
  double catalogue_value;
  double scale;
  if (!rating_value_si(part, rating_name, &catalogue_value))
    return true;
  /* Use a relative tolerance across SI dimensions. An absolute 1e-9 floor
   * would be far too permissive for pF/nF capacitor values. */
  scale = fmax(fabs(catalogue_value), fabs(requested));
  if (scale == 0.0)
    return true;
  return fabs(requested - catalogue_value) <= scale * 1.0e-9;
}

static bool part_has_symbol_pin(const PartRecord *part,
                                const char *pin_number) {
  if (part == NULL || pin_number == NULL)
    return false;
  for (size_t i = 0; i < part->pin_count; ++i) {
    if (part->pins[i].symbol_pin != NULL &&
        strcmp(part->pins[i].symbol_pin, pin_number) == 0)
      return true;
  }
  return false;
}

static char *copy_string_to_arena(Arena *arena, const char *source) {
  size_t length;
  char *copy;
  if (arena == NULL || source == NULL)
    return NULL;
  length = strlen(source);
  if (length == SIZE_MAX)
    return NULL;
  copy = (char *)arena_alloc(arena, length + 1u);
  if (copy == NULL)
    return NULL;
  memcpy(copy, source, length + 1u);
  return copy;
}

static bool build_bindings(Arena *arena,
                           const CopperDesignPipelineOptions *options,
                           const CopperDesignIntent *intent,
                           const CopperIntentResolution *resolution,
                           CopperDesignPipelineResult *out) {
  out->binding_count = intent->component_count;
  out->bindings = out->binding_count
                      ? (EngineeringComponentBinding *)arena_alloc_array(
                            arena, sizeof(*out->bindings), out->binding_count)
                      : NULL;
  if (out->binding_count && out->bindings == NULL)
    return false;
  if (out->binding_count != 0u)
    memset(out->bindings, 0, out->binding_count * sizeof(*out->bindings));

  for (size_t i = 0; i < intent->component_count; ++i) {
    const CopperIntentComponent *ic = &intent->components[i];
    const PartRecord *part = resolution->components[i].selected->part;
    EngineeringComponentBinding *binding = &out->bindings[i];
    bool ambiguous = false;
    const CopperDesignPipelineModelTemplate *model =
        find_model_template(options, ic, part->model_id, &ambiguous);
    binding->reference = ic->reference;
    binding->part = part;
    if (ambiguous) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "MODEL_TEMPLATE_AMBIGUOUS",
                ic->reference,
                "More than one explicit circuit model template matches this "
                "component.");
      return false;
    }
    if (model != NULL) {
      size_t required = element_required_pin_count(model->element.kind);
      if (required == 0u || required != model->pin_count ||
          model->pin_count > COPPER_DESIGN_PIPELINE_MAX_MODEL_PINS) {
        add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "MODEL_TEMPLATE_PIN_COUNT",
                  ic->reference,
                  "Explicit model template has an unsupported kind or "
                  "incorrect terminal count.");
        return false;
      }
      binding->has_element_template = true;
      binding->element_template = model->element;
      binding->element_template.reference = ic->reference;
      binding->pin_count = model->pin_count;
      for (size_t pi = 0; pi < model->pin_count; ++pi) {
        if (model->pin_numbers[pi] == NULL ||
            model->pin_numbers[pi][0] == '\0') {
          add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                    "MODEL_TEMPLATE_PIN_MISSING", ic->reference,
                    "Explicit model template must name every terminal pin in "
                    "circuit terminal order.");
          return false;
        }
        if (!part_has_symbol_pin(part, model->pin_numbers[pi])) {
          add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                    "MODEL_TEMPLATE_PIN_UNKNOWN", ic->reference,
                    "Explicit model terminal refers to a pin absent from the "
                    "resolved symbol pin inventory.");
          return false;
        }
        for (size_t previous = 0; previous < pi; ++previous) {
          if (strcmp(model->pin_numbers[previous], model->pin_numbers[pi]) ==
              0) {
            add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                      "MODEL_TEMPLATE_PIN_DUPLICATE", ic->reference,
                      "Explicit model template maps multiple circuit terminals "
                      "to the same symbol pin.");
            return false;
          }
        }
        binding->pin_numbers[pi] =
            copy_string_to_arena(arena, model->pin_numbers[pi]);
        if (binding->pin_numbers[pi] == NULL) {
          add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                    "MODEL_TEMPLATE_COPY_FAILED", ic->reference,
                    "Could not copy model pin mapping into the pipeline result "
                    "arena.");
          return false;
        }
      }
      if (model->use_intent_value) {
        PipelineDimension dimension =
            dimension_for_element(model->element.kind);
        double value_si;
        if (dimension == PIPE_DIM_INVALID || ic->value == NULL ||
            !parse_engineering_value(ic->value, dimension, &value_si)) {
          add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "MODEL_VALUE_INVALID",
                    ic->reference,
                    "Intent value is missing or cannot be parsed for the "
                    "explicit circuit model.");
          return false;
        }
        binding->element_template.value_si = value_si;
        if (model->element.kind == CIRCUIT_VOLTAGE_SOURCE ||
            model->element.kind == CIRCUIT_CURRENT_SOURCE)
          binding->element_template.has_dc_value = true;
      }
      /* Explicit models may represent supplies, test fixtures or active
       * devices. The model template is authoritative; catalogue identity
       * remains available in the resolution result, but is not passed as
       * a passive stress model to the legacy engineering loop. */
      continue;
    }

    /* A connector is a physical topology component, not an implicit
     * electrical element. Explicit model templates (handled above) remain
     * available for connector-backed test fixtures and supplies. */
    if (part->kind == PART_KIND_CONNECTOR) {
      if (part->pins == NULL || part->pin_count == 0u ||
          part->pin_count > PART_CATALOGUE_MAX_PINS) {
        add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                  "CONNECTOR_PIN_INVENTORY_INVALID", ic->reference,
                  "Physical-only connector requires a non-empty, bounded "
                  "symbol-pin inventory.");
        return false;
      }
      binding->part = part;
      binding->physical_only = true;
      /* Do not copy connector pins into the four-terminal MNA mapping.
       * The complete catalogue pin inventory remains on binding->part. */
      for (size_t pi = 0; pi < part->pin_count; ++pi) {
        const char *symbol_pin = part->pins[pi].symbol_pin;
        if (symbol_pin == NULL || symbol_pin[0] == '\0' ||
            !part_has_symbol_pin(part, symbol_pin)) {
          add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                    "CONNECTOR_SYMBOL_PIN_INVALID", ic->reference,
                    "Every physical-only connector terminal must map to a "
                    "valid symbol pin.");
          return false;
        }
        for (size_t previous = 0; previous < pi; ++previous) {
          if (strcmp(part->pins[previous].symbol_pin, symbol_pin) == 0) {
            add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                      "CONNECTOR_SYMBOL_PIN_DUPLICATE", ic->reference,
                      "Physical-only connector contains duplicate "
                      "symbol-pin mappings.");
            return false;
          }
        }
      }
      continue;
    }

    PipelineDimension dimension = dimension_for_part(part->kind);
    if (dimension == PIPE_DIM_INVALID) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "MODEL_TEMPLATE_REQUIRED",
                ic->reference,
                "This component kind requires an explicit circuit model "
                "template; Copper will not invent a generic model.");
      return false;
    }
    if (part->pin_count == 0u ||
        part->pin_count > COPPER_DESIGN_PIPELINE_MAX_MODEL_PINS) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                "PASSIVE_PIN_COUNT_UNSUPPORTED", ic->reference,
                "Passive catalogue model must expose one to four explicit "
                "symbol pins.");
      return false;
    }

    binding->pin_count = part->pin_count;
    for (size_t pi = 0; pi < part->pin_count; ++pi)
      binding->pin_numbers[pi] = part->pins[pi].symbol_pin;
    if (ic->value != NULL) {
      double value_si;
      if (!parse_engineering_value(ic->value, dimension, &value_si) ||
          value_si <= 0.0) {
        add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "COMPONENT_VALUE_INVALID",
                  ic->reference,
                  "Component value is not valid positive SI engineering "
                  "notation for its catalogue kind.");
        return false;
      }
      PartRatingName rating_name = rating_for_kind(part->kind);
      if (!value_matches_catalogue(part, value_si, rating_name)) {
        add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "VALUE_CATALOGUE_MISMATCH",
                  ic->reference,
                  "Requested nominal value conflicts with the selected "
                  "catalogue part's nominal/typical rating. Resolve a matching "
                  "MPN or remove the contradictory value.");
        return false;
      }
      binding->has_value_override = true;
      binding->value_override_si = value_si;
    }
  }
  out->bindings_complete = true;
  return true;
}

static bool parse_requirement_scalar(const char *text, double *out) {
  char *end = NULL;
  double value;
  if (text == NULL || out == NULL)
    return false;
  errno = 0;
  value = strtod(skip_space(text), &end);
  if (end == skip_space(text) || errno == ERANGE || !isfinite(value))
    return false;
  if (skip_space(end)[0] != '\0')
    return false;
  *out = value;
  return true;
}

static bool unit_to_volts(const char *unit, double *scale) {
  if (text_equal_ci(unit, "v") || text_equal_ci(unit, "volt") ||
      text_equal_ci(unit, "volts")) {
    *scale = 1.0;
    return true;
  }
  if (text_equal_ci(unit, "mv")) {
    *scale = 1.0e-3;
    return true;
  }
  if (text_equal_ci(unit, "uv")) {
    *scale = 1.0e-6;
    return true;
  }
  return false;
}

static void evaluate_requirements(Arena *arena,
                                  const CopperDesignIntent *intent,
                                  CopperDesignPipelineResult *out) {
  out->requirement_count = intent->requirement_count;
  out->requirements =
      out->requirement_count
          ? (CopperDesignPipelineRequirement *)arena_alloc_array(
                arena, sizeof(*out->requirements), out->requirement_count)
          : NULL;
  if (out->requirement_count && out->requirements == NULL)
    return;
  if (out->requirement_count != 0u)
    memset(out->requirements, 0,
           out->requirement_count * sizeof(*out->requirements));
  out->requirements_evaluated = true;
  out->requirements_passed = true;
  for (size_t i = 0; i < intent->requirement_count; ++i) {
    const CopperIntentRequirement *source = &intent->requirements[i];
    CopperDesignPipelineRequirement *requirement = &out->requirements[i];
    requirement->name = source->name;
    requirement->type = source->type;
    requirement->net = source->net;
    requirement->unit = source->unit;
    if (source->type == NULL ||
        strcmp(source->type, "dc_output_voltage") != 0) {
      add_issue(out, COPPER_PIPELINE_ISSUE_WARNING, "REQUIREMENT_UNSUPPORTED",
                source->net,
                "Only dc_output_voltage requirements are evaluated by this "
                "pipeline milestone.");
      out->requirements_passed = false;
      out->requirements_evaluated = false;
      continue;
    }
    requirement->supported = true;
    double target = 0.0, tolerance = 0.0, scale = 0.0;
    if (!parse_requirement_scalar(source->target, &target) ||
        (source->tolerance != NULL &&
         !parse_requirement_scalar(source->tolerance, &tolerance)) ||
        tolerance < 0.0 || !unit_to_volts(source->unit, &scale)) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "REQUIREMENT_INVALID",
                source->net,
                "DC voltage requirement target, tolerance or unit is invalid.");
      out->requirements_passed = false;
      out->requirements_evaluated = false;
      continue;
    }
    requirement->target_si = target * scale;
    requirement->tolerance_si = tolerance * scale;
    size_t net_index = intent_net_index(intent, source->net);
    if (net_index == SIZE_MAX || net_index >= out->engineering.net_node_count ||
        out->engineering.operating_point.node_voltages_v == NULL) {
      add_issue(
          out, COPPER_PIPELINE_ISSUE_ERROR, "REQUIREMENT_NET_UNAVAILABLE",
          source->net,
          "Requirement references a net whose MNA voltage is unavailable.");
      out->requirements_passed = false;
      out->requirements_evaluated = false;
      continue;
    }
    uint32_t node = out->engineering.net_nodes[net_index];
    if (node >= out->engineering.operating_point.node_voltage_count) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR,
                "REQUIREMENT_NODE_OUT_OF_RANGE", source->net,
                "Mapped MNA node index is outside the operating-point voltage "
                "array.");
      out->requirements_passed = false;
      out->requirements_evaluated = false;
      continue;
    }
    requirement->actual_si =
        out->engineering.operating_point.node_voltages_v[node];
    requirement->absolute_error_si =
        fabs(requirement->actual_si - requirement->target_si);
    requirement->evaluated = true;
    requirement->passed =
        requirement->absolute_error_si <= requirement->tolerance_si;
    if (!requirement->passed) {
      add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "REQUIREMENT_FAILED",
                source->net,
                "Measured DC output voltage is outside the requested absolute "
                "tolerance.");
      out->requirements_passed = false;
    }
  }
}

static CopperDesignStateStatus register_runtime_artifact(
    CopperDesignState *state, const char *key, CopperArtifactType type,
    const char *path, CopperArtifactStatus status,
    const char *const *dependencies, size_t dependency_count,
    CopperDesignStateError *error) {
  CopperArtifactSpec spec;
  memset(&spec, 0, sizeof(spec));
  spec.key = key;
  spec.type = type;
  spec.path = path;
  spec.status = status;
  spec.dependencies = dependencies;
  spec.dependency_count = dependency_count;
  return copper_design_state_register_artifact(state, &spec, error);
}

static CopperDesignStateStatus
set_stage(CopperDesignState *state, CopperPipelineStage stage,
          CopperPipelineStatus status, const char *summary,
          const char *artifact_key, CopperDesignStateError *error) {
  CopperPipelineStageSpec spec;
  memset(&spec, 0, sizeof(spec));
  spec.stage = stage;
  spec.status = status;
  spec.summary = summary;
  spec.input_artifact_keys = artifact_key != NULL ? &artifact_key : NULL;
  spec.input_artifact_count = artifact_key != NULL ? 1u : 0u;
  return copper_design_state_set_pipeline_stage(state, &spec, error);
}

static CopperDesignStateStatus
record_pipeline_evidence(CopperDesignState *state,
                         const CopperDesignPipelineResult *result,
                         CopperDesignStateError *error) {
  char key[96];
  CopperEvidenceSpec evidence;
  if (result->engineering.simulation_converged) {
    const MnaOperatingPoint *op = &result->engineering.operating_point;
    if (op->diagnostics_available) {
      memset(&evidence, 0, sizeof(evidence));
      evidence.key = "intent.mna.scaled_residual";
      evidence.category = COPPER_EVIDENCE_ELECTRICAL;
      evidence.severity = COPPER_EVIDENCE_INFO;
      evidence.verdict = COPPER_EVIDENCE_VERDICT_PASS;
      evidence.subject = "DC operating point";
      evidence.metric = "scaled_residual";
      evidence.message = "Scaled residual reported by the existing MNA solver.";
      evidence.unit = "1";
      evidence.source_artifact_key = "pipeline.mna";
      evidence.has_actual = true;
      evidence.actual = op->scaled_residual;
      CopperDesignStateStatus status =
          copper_design_state_record_evidence(state, &evidence, error);
      if (status != COPPER_DESIGN_STATE_OK)
        return status;
      memset(&evidence, 0, sizeof(evidence));
      evidence.key = "intent.mna.iterations";
      evidence.category = COPPER_EVIDENCE_ELECTRICAL;
      evidence.severity = COPPER_EVIDENCE_INFO;
      evidence.verdict = COPPER_EVIDENCE_VERDICT_PASS;
      evidence.subject = "DC operating point";
      evidence.metric = "newton_iterations";
      evidence.message = "Accepted Newton iteration count.";
      evidence.unit = "count";
      evidence.source_artifact_key = "pipeline.mna";
      evidence.has_actual = true;
      evidence.actual = (double)op->iterations;
      status = copper_design_state_record_evidence(state, &evidence, error);
      if (status != COPPER_DESIGN_STATE_OK)
        return status;
    }
    for (size_t ni = 0; ni < result->intent->net_count; ++ni) {
      (void)snprintf(key, sizeof(key), "intent.mna.net.%03zu.voltage", ni);
      memset(&evidence, 0, sizeof(evidence));
      evidence.key = key;
      evidence.category = COPPER_EVIDENCE_ELECTRICAL;
      evidence.severity = COPPER_EVIDENCE_INFO;
      bool node_mapping_available = result->engineering.net_nodes != NULL &&
                                    ni < result->engineering.net_node_count;
      uint32_t node = node_mapping_available ? result->engineering.net_nodes[ni]
                                             : UINT32_MAX;
      node_mapping_available =
          node_mapping_available &&
          node < result->engineering.operating_point.node_voltage_count;
      evidence.verdict = node_mapping_available
                             ? COPPER_EVIDENCE_VERDICT_PASS
                             : COPPER_EVIDENCE_VERDICT_UNVERIFIED;
      evidence.severity = node_mapping_available ? COPPER_EVIDENCE_INFO
                                                 : COPPER_EVIDENCE_WARNING;
      evidence.subject = result->intent->nets[ni].name;
      evidence.metric = "node_voltage";
      evidence.message = node_mapping_available
                             ? "DC node voltage mapped from the intent net."
                             : "MNA converged, but this intent net has no "
                               "valid node-voltage mapping.";
      evidence.unit = "V";
      evidence.source_artifact_key = "pipeline.mna";
      if (node_mapping_available) {
        evidence.has_actual = true;
        evidence.actual =
            result->engineering.operating_point.node_voltages_v[node];
      }
      CopperDesignStateStatus status =
          copper_design_state_record_evidence(state, &evidence, error);
      if (status != COPPER_DESIGN_STATE_OK)
        return status;
    }
  }
  for (size_t i = 0; i < result->requirement_count; ++i) {
    const CopperDesignPipelineRequirement *requirement =
        &result->requirements[i];
    (void)snprintf(key, sizeof(key), "intent.requirement.%03zu", i);
    memset(&evidence, 0, sizeof(evidence));
    evidence.key = key;
    evidence.category = COPPER_EVIDENCE_ELECTRICAL;
    evidence.severity = requirement->passed      ? COPPER_EVIDENCE_INFO
                        : requirement->evaluated ? COPPER_EVIDENCE_ERROR
                                                 : COPPER_EVIDENCE_WARNING;
    evidence.verdict = requirement->passed ? COPPER_EVIDENCE_VERDICT_PASS
                       : requirement->evaluated
                           ? COPPER_EVIDENCE_VERDICT_FAIL
                           : COPPER_EVIDENCE_VERDICT_UNVERIFIED;
    evidence.subject = requirement->net;
    evidence.metric = "dc_output_voltage";
    evidence.message =
        requirement->evaluated
            ? "DC output voltage evaluated against the intent target and "
              "tolerance."
            : "Requirement was not evaluated by this pipeline milestone.";
    evidence.unit = "V";
    evidence.source_artifact_key = "pipeline.mna";
    evidence.has_actual = requirement->evaluated;
    evidence.actual = requirement->actual_si;
    evidence.has_lower_bound = true;
    evidence.lower_bound = requirement->target_si - requirement->tolerance_si;
    evidence.has_upper_bound = true;
    evidence.upper_bound = requirement->target_si + requirement->tolerance_si;
    CopperDesignStateStatus status =
        copper_design_state_record_evidence(state, &evidence, error);
    if (status != COPPER_DESIGN_STATE_OK)
      return status;
  }
  return COPPER_DESIGN_STATE_OK;
}

static CopperDesignPipelineStatus
capture_state(CopperDesignState *state,
              const CopperDesignPipelineResult *result) {
  CopperDesignStateError error;
  CopperDesignStateStatus status;
  const char *dep_intent[] = {"pipeline.intent"};
  const char *dep_resolution[] = {"pipeline.resolution"};
  const char *dep_topology[] = {"pipeline.topology"};
  const char *dep_circuit[] = {"pipeline.circuit"};
  if (!copper_design_state_has_candidate(state))
    return COPPER_DESIGN_PIPELINE_ERR_STATE;

  status = register_runtime_artifact(
      state, "pipeline.intent", COPPER_ARTIFACT_INTENT,
      result->intent_source_path, COPPER_ARTIFACT_PASS, NULL, 0u, &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;
  status = set_stage(state, COPPER_STAGE_INTENT, COPPER_PIPELINE_PASS,
                     "Structured design intent parsed and schema-validated.",
                     "pipeline.intent", &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;

  CopperArtifactStatus resolution_artifact = result->resolution_complete
                                                 ? COPPER_ARTIFACT_PASS
                                                 : COPPER_ARTIFACT_UNVERIFIED;
  status = register_runtime_artifact(
      state, "pipeline.resolution", COPPER_ARTIFACT_RESOLUTION, NULL,
      resolution_artifact, dep_intent, 1u, &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;
  status =
      set_stage(state, COPPER_STAGE_RESOLUTION,
                result->resolution_complete ? COPPER_PIPELINE_PASS
                                            : COPPER_PIPELINE_UNVERIFIED,
                result->resolution_complete
                    ? "All requested components and pin assignments resolved."
                    : "Resolution is incomplete; see pipeline diagnostics.",
                "pipeline.resolution", &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;

  CopperArtifactStatus topology_artifact = result->topology_complete
                                               ? COPPER_ARTIFACT_PASS
                                               : COPPER_ARTIFACT_UNVERIFIED;
  status = register_runtime_artifact(
      state, "pipeline.topology", COPPER_ARTIFACT_TOPOLOGY, NULL,
      topology_artifact, dep_resolution, 1u, &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;
  status = set_stage(state, COPPER_STAGE_TOPOLOGY,
                     result->topology_complete && result->resolution_complete
                         ? COPPER_PIPELINE_PASS
                         : COPPER_PIPELINE_UNVERIFIED,
                     result->topology_complete
                         ? "Logical electrical topology synthesized."
                         : "Topology is unavailable or incomplete.",
                     "pipeline.topology", &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;

  CopperArtifactStatus circuit_artifact = result->engineering.circuit_built
                                              ? COPPER_ARTIFACT_PASS
                                              : COPPER_ARTIFACT_UNVERIFIED;
  status = register_runtime_artifact(
      state, "pipeline.circuit", COPPER_ARTIFACT_CIRCUIT, NULL,
      circuit_artifact, dep_topology, 1u, &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;
  status =
      set_stage(state, COPPER_STAGE_CIRCUIT,
                result->engineering.circuit_built && result->topology_complete
                    ? COPPER_PIPELINE_PASS
                    : COPPER_PIPELINE_UNVERIFIED,
                result->engineering.circuit_built
                    ? "Circuit elements generated from resolved parts and "
                      "explicit models."
                    : "Circuit construction did not complete.",
                "pipeline.circuit", &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;

  CopperArtifactStatus mna_artifact =
      result->engineering.simulation_converged   ? COPPER_ARTIFACT_PASS
      : result->engineering.simulation_attempted ? COPPER_ARTIFACT_FAIL
                                                 : COPPER_ARTIFACT_UNVERIFIED;
  status = register_runtime_artifact(state, "pipeline.mna",
                                     COPPER_ARTIFACT_MNA_RESULT, NULL,
                                     mna_artifact, dep_circuit, 1u, &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;
  CopperPipelineStatus mna_stage_status =
      result->engineering.simulation_converged   ? COPPER_PIPELINE_PASS
      : result->engineering.simulation_attempted ? COPPER_PIPELINE_FAIL
                                                 : COPPER_PIPELINE_UNVERIFIED;
  status = set_stage(
      state, COPPER_STAGE_MNA_BASELINE, mna_stage_status,
      result->engineering.simulation_converged
          ? "DC operating point converged."
          : "DC operating point did not converge or was not attempted.",
      "pipeline.mna", &error);
  if (status != COPPER_DESIGN_STATE_OK)
    return COPPER_DESIGN_PIPELINE_ERR_STATE;
  status = record_pipeline_evidence(state, result, &error);
  return status == COPPER_DESIGN_STATE_OK ? COPPER_DESIGN_PIPELINE_OK
                                          : COPPER_DESIGN_PIPELINE_ERR_STATE;
}

const char *
copper_design_pipeline_status_name(CopperDesignPipelineStatus status) {
  switch (status) {
  case COPPER_DESIGN_PIPELINE_OK:
    return "OK";
  case COPPER_DESIGN_PIPELINE_PARTIAL:
    return "PARTIAL";
  case COPPER_DESIGN_PIPELINE_REJECTED:
    return "REJECTED";
  case COPPER_DESIGN_PIPELINE_ERR_ARGUMENT:
    return "ERR_ARGUMENT";
  case COPPER_DESIGN_PIPELINE_ERR_MEMORY:
    return "ERR_MEMORY";
  case COPPER_DESIGN_PIPELINE_ERR_INTENT:
    return "ERR_INTENT";
  case COPPER_DESIGN_PIPELINE_ERR_RESOLUTION:
    return "ERR_RESOLUTION";
  case COPPER_DESIGN_PIPELINE_ERR_TOPOLOGY:
    return "ERR_TOPOLOGY";
  case COPPER_DESIGN_PIPELINE_ERR_CIRCUIT:
    return "ERR_CIRCUIT";
  case COPPER_DESIGN_PIPELINE_ERR_SIMULATION:
    return "ERR_SIMULATION";
  case COPPER_DESIGN_PIPELINE_ERR_STATE:
    return "ERR_STATE";
  default:
    return "UNKNOWN";
  }
}

static bool options_valid(const CopperDesignPipelineOptions *options) {
  return options != NULL && options->catalogues != NULL &&
         options->catalogue_count > 0u &&
         (!options->check_kicad_assets || options->asset_roots != NULL) &&
         (options->model_template_count == 0u ||
          options->model_templates != NULL);
}

CopperDesignPipelineStatus
copper_design_pipeline_run(Arena *arena, const CopperDesignIntent *intent,
                           const CopperDesignPipelineOptions *options,
                           CopperDesignPipelineResult *out) {
  if (arena == NULL || intent == NULL || !options_valid(options) ||
      out == NULL || intent->schema_version != COPPER_DESIGN_INTENT_VERSION ||
      (intent->component_count != 0u && intent->components == NULL) ||
      (intent->net_count != 0u && intent->nets == NULL) ||
      (intent->connection_count != 0u && intent->connections == NULL) ||
      (intent->no_connect_count != 0u && intent->no_connects == NULL) ||
      (intent->requirement_count != 0u && intent->requirements == NULL))
    return COPPER_DESIGN_PIPELINE_ERR_ARGUMENT;
  const char *intent_source_path = options->intent_source_path;
  memset(out, 0, sizeof(*out));
  out->intent = intent;
  out->intent_source_path = intent_source_path;
  size_t issue_capacity = PIPELINE_ISSUE_CAPACITY_BASE;
  if (intent->component_count > (SIZE_MAX - issue_capacity) / 2u)
    return COPPER_DESIGN_PIPELINE_ERR_MEMORY;
  issue_capacity += intent->component_count * 2u;
  if (intent->connection_count > (SIZE_MAX - issue_capacity) / 3u)
    return COPPER_DESIGN_PIPELINE_ERR_MEMORY;
  issue_capacity += intent->connection_count * 3u;
  if (intent->no_connect_count > (SIZE_MAX - issue_capacity) / 3u)
    return COPPER_DESIGN_PIPELINE_ERR_MEMORY;
  issue_capacity += intent->no_connect_count * 3u;
  if (intent->requirement_count > (SIZE_MAX - issue_capacity) / 2u)
    return COPPER_DESIGN_PIPELINE_ERR_MEMORY;
  issue_capacity += intent->requirement_count * 2u;
  out->issue_capacity = issue_capacity;
  out->issues = (CopperDesignPipelineIssue *)arena_alloc_array(
      arena, sizeof(*out->issues), out->issue_capacity);
  if (out->issues == NULL)
    return COPPER_DESIGN_PIPELINE_ERR_MEMORY;

  CopperIntentResolverOptions resolver_options;
  memset(&resolver_options, 0, sizeof(resolver_options));
  resolver_options.catalogues = options->catalogues;
  resolver_options.catalogue_count = options->catalogue_count;
  resolver_options.asset_roots = options->asset_roots;
  resolver_options.check_kicad_assets = options->check_kicad_assets;
  resolver_options.require_symbol = options->require_symbol;
  resolver_options.require_footprint = options->require_footprint;
  resolver_options.require_verified_identity =
      options->require_verified_identity;
  CopperIntentResolveStatus resolve_status =
      copper_intent_resolve(arena, intent, &resolver_options, &out->resolution);
  if (resolve_status == COPPER_INTENT_RESOLVE_ERR_ARGUMENT ||
      resolve_status == COPPER_INTENT_RESOLVE_ERR_MEMORY) {
    out->status = resolve_status == COPPER_INTENT_RESOLVE_ERR_MEMORY
                      ? COPPER_DESIGN_PIPELINE_ERR_MEMORY
                      : COPPER_DESIGN_PIPELINE_ERR_ARGUMENT;
    return out->status;
  }
  /* Electrical topology only needs a valid logical pin inventory. A missing
   * footprint-pad mapping blocks PCB readiness, not circuit construction. */
  out->resolution_complete = out->resolution.all_connections_resolved &&
                             out->resolution.all_no_connects_resolved;
  for (size_t i = 0; i < out->resolution.component_count; ++i) {
    const CopperIntentResolvedComponent *resolved =
        &out->resolution.components[i];
    if (resolved->part_status != DESIGN_RESOLVE_OK ||
        resolved->selected == NULL || resolved->selected->part == NULL ||
        !resolved->logical_pin_inventory_complete) {
      out->resolution_complete = false;
      break;
    }
  }
  out->pcb_assets_verified = options->check_kicad_assets &&
                             out->resolution.all_assets_checked &&
                             out->resolution.all_assets_resolved;
  for (size_t i = 0; i < out->resolution.issue_count; ++i) {
    const CopperIntentResolveIssue *issue = &out->resolution.issues[i];
    CopperDesignPipelineIssueSeverity severity =
        issue->code == COPPER_INTENT_ISSUE_DFM_DEFAULTED ||
                issue->code == COPPER_INTENT_ISSUE_DFM_PROFILE_UNVERIFIED ||
                issue->code == COPPER_INTENT_ISSUE_DFM_RULES_NOT_LOADED
            ? COPPER_PIPELINE_ISSUE_WARNING
            : COPPER_PIPELINE_ISSUE_ERROR;
    (void)add_issue(out, severity,
                    copper_intent_resolve_issue_name(issue->code),
                    issue->reference, issue->message);
  }
  if (!out->resolution_complete) {
    add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "RESOLUTION_INCOMPLETE", NULL,
              "One or more parts, logical pin inventories, connections or "
              "no-connect declarations did not resolve.");
    out->status = COPPER_DESIGN_PIPELINE_PARTIAL;
    if (options->design_state != NULL &&
        capture_state(options->design_state, out) != COPPER_DESIGN_PIPELINE_OK)
      out->status = COPPER_DESIGN_PIPELINE_ERR_STATE;
    return out->status;
  }

  if (!build_topology(arena, intent, &out->resolution, out)) {
    out->status = COPPER_DESIGN_PIPELINE_ERR_TOPOLOGY;
    if (options->design_state != NULL &&
        capture_state(options->design_state, out) != COPPER_DESIGN_PIPELINE_OK)
      out->status = COPPER_DESIGN_PIPELINE_ERR_STATE;
    return out->status;
  }

  /*
   * R2.6: Electrical netlist verification.
   *
   * This must run after topology construction and before
   * circuit binding and MNA.
   */
  if (options->verify_netlist || options->require_netlist_verification) {
    CopperNetlistVerifyOptions default_netlist_options =
        copper_netlist_verify_default_options();
    const CopperNetlistVerifyOptions *netlist_options =
        options->netlist_verify_options != NULL
            ? options->netlist_verify_options
            : &default_netlist_options;
    CopperNetlistVerifyStatus verify_status = copper_netlist_verify(
        arena, &out->topology, netlist_options, &out->netlist_verification);

    if (verify_status == COPPER_NETLIST_VERIFY_ERR_ARGUMENT ||
        verify_status == COPPER_NETLIST_VERIFY_ERR_MEMORY) {
      out->status = verify_status == COPPER_NETLIST_VERIFY_ERR_MEMORY
                        ? COPPER_DESIGN_PIPELINE_ERR_MEMORY
                        : COPPER_DESIGN_PIPELINE_ERR_ARGUMENT;
      return out->status;
    }

    out->netlist_verification_available = true;
    out->netlist_verification_passed =
        verify_status == COPPER_NETLIST_VERIFY_PASS;

    if (!out->netlist_verification_passed) {
      CopperDesignPipelineIssueSeverity severity =
          verify_status == COPPER_NETLIST_VERIFY_FAIL
              ? COPPER_PIPELINE_ISSUE_ERROR
              : COPPER_PIPELINE_ISSUE_WARNING;

      (void)add_issue(out, severity, "NETLIST_VERIFICATION_NOT_PASS", NULL,
                      copper_netlist_verify_status_name(verify_status));
    }

    /*
     * A known electrical contradiction rejects the candidate.
     * UNVERIFIED allows analysis to continue, but prevents
     * electrical_ready from becoming true.
     */
    if (verify_status == COPPER_NETLIST_VERIFY_FAIL) {
      out->status = COPPER_DESIGN_PIPELINE_REJECTED;

      if (options->design_state != NULL &&
          capture_state(options->design_state, out) !=
              COPPER_DESIGN_PIPELINE_OK) {
        out->status = COPPER_DESIGN_PIPELINE_ERR_STATE;
      }

      return out->status;
    }
  }

  /*
   * R2.9: Mandatory companion-component verification.
   *
   * This evaluates existing design-intent components.
   * It does not invent or insert parts.
   */
  PartCompanionVerifyStatus companion_status = part_companion_verify(
      arena, intent, &out->resolution, &out->companion_verification);

  if (companion_status == PART_COMPANION_VERIFY_ERR_MEMORY ||
      companion_status == PART_COMPANION_VERIFY_ERR_ARGUMENT) {

    out->status = companion_status == PART_COMPANION_VERIFY_ERR_MEMORY
                      ? COPPER_DESIGN_PIPELINE_ERR_MEMORY
                      : COPPER_DESIGN_PIPELINE_ERR_ARGUMENT;

    return out->status;
  }

  out->companion_verification_available = true;

  out->companion_connectivity_passed =
      out->companion_verification.connectivity_passed;

  out->companion_placement_verified =
      out->companion_verification.placement_verified;

  /*
   * Keep the detailed findings inside the dedicated
   * companion-verification result.
   *
   * Only add one summary finding to the pipeline issue list.
   * Its capacity was allocated before catalogue resolution.
   */
  if (companion_status != PART_COMPANION_VERIFY_PASS) {

    CopperDesignPipelineIssueSeverity severity =
        companion_status == PART_COMPANION_VERIFY_FAIL
            ? COPPER_PIPELINE_ISSUE_ERROR
            : COPPER_PIPELINE_ISSUE_WARNING;

    (void)add_issue(out, severity, "COMPANION_VERIFICATION_NOT_PASS", NULL,
                    "One or more mandatory companion requirements are missing "
                    "or unverified.");
  }

  if (!build_bindings(arena, options, intent, &out->resolution, out)) {
    out->status = COPPER_DESIGN_PIPELINE_REJECTED;
    if (options->design_state != NULL &&
        capture_state(options->design_state, out) != COPPER_DESIGN_PIPELINE_OK)
      out->status = COPPER_DESIGN_PIPELINE_ERR_STATE;
    return out->status;
  }

  EngineeringLoopOptions defaults = engineering_loop_default_options();
  const EngineeringLoopOptions *engineering_options =
      options->engineering_options != NULL ? options->engineering_options
                                           : &defaults;
  EngineeringLoopStatus engineering_status = engineering_loop_run(
      arena, &out->topology, out->bindings, out->binding_count, NULL, NULL,
      NULL, engineering_options, &out->engineering);
  if (engineering_status != ENGINEERING_LOOP_OK) {
    out->status = engineering_status == ENGINEERING_LOOP_ERR_MEMORY
                      ? COPPER_DESIGN_PIPELINE_ERR_MEMORY
                      : COPPER_DESIGN_PIPELINE_ERR_CIRCUIT;
    (void)add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "ENGINEERING_LOOP_FAILED",
                    NULL, engineering_loop_status_name(engineering_status));
    if (options->design_state != NULL &&
        capture_state(options->design_state, out) != COPPER_DESIGN_PIPELINE_OK)
      out->status = COPPER_DESIGN_PIPELINE_ERR_STATE;
    return out->status;
  }
  if (!out->engineering.circuit_built) {
    out->status = COPPER_DESIGN_PIPELINE_ERR_CIRCUIT;
    add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "CIRCUIT_BUILD_FAILED", NULL,
              "The existing engineering loop could not construct a complete "
              "circuit from the generated bindings.");
    if (options->design_state != NULL &&
        capture_state(options->design_state, out) != COPPER_DESIGN_PIPELINE_OK)
      out->status = COPPER_DESIGN_PIPELINE_ERR_STATE;
    return out->status;
  }
  if (!out->engineering.simulation_converged) {
    out->status = COPPER_DESIGN_PIPELINE_ERR_SIMULATION;
    add_issue(out, COPPER_PIPELINE_ISSUE_ERROR, "MNA_NOT_CONVERGED", NULL,
              mna_status_name(out->engineering.simulation_status));
    if (options->design_state != NULL &&
        capture_state(options->design_state, out) != COPPER_DESIGN_PIPELINE_OK)
      out->status = COPPER_DESIGN_PIPELINE_ERR_STATE;
    return out->status;
  }

  /* Electrical readiness is a circuit-analysis verdict. Companion-list
   * completeness and placement are separate release/manufacturing gates. */
  out->electrical_ready = out->engineering.electrical_ready &&
                          (!out->netlist_verification_available ||
                           out->netlist_verification_passed) &&
                          (!options->require_netlist_verification ||
                           (out->netlist_verification_available &&
                            out->netlist_verification_passed));
  evaluate_requirements(arena, intent, out);
  if (out->requirement_count && out->requirements == NULL) {
    out->status = COPPER_DESIGN_PIPELINE_ERR_MEMORY;
    return out->status;
  }
  if (options->design_state != NULL) {
    CopperDesignPipelineStatus state_status =
        capture_state(options->design_state, out);
    if (state_status != COPPER_DESIGN_PIPELINE_OK) {
      out->status = state_status;
      return out->status;
    }
  }
  if (!out->electrical_ready || !out->requirements_passed) {
    /* This pipeline reports pre-layout electrical/MNA readiness. Companion
     * completeness is reported independently and gates fabrication readiness,
     * which is evaluated by the release pipeline. */
    out->status = COPPER_DESIGN_PIPELINE_PARTIAL;
    return out->status;
  }
  out->status = COPPER_DESIGN_PIPELINE_OK;
  return out->status;
}

CopperDesignPipelineStatus
copper_design_pipeline_run_json(Arena *arena, const char *json,
                                size_t json_length,
                                const CopperDesignPipelineOptions *options,
                                CopperDesignPipelineResult *out) {
  CopperDesignIntent parsed;
  CopperDesignIntentError parse_error;
  CopperDesignPipelineStatus status;
  if (arena == NULL || json == NULL || out == NULL || !options_valid(options))
    return COPPER_DESIGN_PIPELINE_ERR_ARGUMENT;
  memset(out, 0, sizeof(*out));
  CopperDesignIntentStatus parse_status = copper_design_intent_parse(
      arena, json, json_length, &parsed, &parse_error);
  if (parse_status != COPPER_INTENT_OK) {
    out->intent_error = parse_error;
    out->status = COPPER_DESIGN_PIPELINE_ERR_INTENT;
    return out->status;
  }
  status = copper_design_pipeline_run(arena, &parsed, options, out);
  /* run() clears and rebuilds the result. Keep an owned copy of the parsed
   * typed intent inside the result so all public pointers remain valid. */
  out->parsed_intent = parsed;
  out->intent = &out->parsed_intent;
  out->intent_parsed = true;
  return status;
}

static bool append_text(char *buffer, size_t capacity, size_t *used,
                        const char *format, ...) {
  va_list args;
  int count;
  if (buffer == NULL || used == NULL || *used >= capacity)
    return false;
  va_start(args, format);
  count = vsnprintf(buffer + *used, capacity - *used, format, args);
  va_end(args);
  if (count < 0 || (size_t)count >= capacity - *used)
    return false;
  *used += (size_t)count;
  return true;
}

char *
copper_design_pipeline_report_to_text(Arena *arena,
                                      const CopperDesignPipelineResult *result,
                                      size_t *out_length) {
  char *buffer;
  size_t used = 0u;
  if (out_length != NULL)
    *out_length = 0u;
  if (arena == NULL || result == NULL)
    return NULL;
  buffer = (char *)arena_alloc(arena, PIPELINE_TEXT_CAPACITY);
  if (buffer == NULL)
    return NULL;
  buffer[0] = '\0';
  if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                   "COPPER INTENT-TO-MNA PIPELINE REPORT\n"
                   "====================================\n"
                   "SCOPE: PRE-LAYOUT ELECTRICAL ANALYSIS ONLY\n"
                   "Native schematic/PCB generation: NOT PERFORMED\n"
                   "PCB conductor extraction / post-layout MNA: NOT PERFORMED\n"
                   "DFM / Gerber / Excellon release: NOT PERFORMED\n\n"
                   "Design: %s\n"
                   "Status: %s\n"
                   "Components: %zu\nNets: %zu\nConnections: %zu\n"
                   "Resolution complete: %s\nTopology complete: %s\n"
                   "Circuit built: %s\nMNA attempted: %s\nMNA converged: %s\n"
                   "Electrical ready: %s\nPCB assets verified: %s\n\n",
                   result->intent && result->intent->name ? result->intent->name
                                                          : "(unnamed)",
                   copper_design_pipeline_status_name(result->status),
                   result->intent ? result->intent->component_count : 0u,
                   result->intent ? result->intent->net_count : 0u,
                   result->intent ? result->intent->connection_count : 0u,
                   result->resolution_complete ? "YES" : "NO",
                   result->topology_complete ? "YES" : "NO",
                   result->engineering.circuit_built ? "YES" : "NO",
                   result->engineering.simulation_attempted ? "YES" : "NO",
                   result->engineering.simulation_converged ? "YES" : "NO",
                   result->electrical_ready ? "YES" : "NO",
                   result->pcb_assets_verified ? "YES" : "NO"))
    return NULL;

  if (result->netlist_verification_available) {
    const CopperNetlistVerifyResult *vr = &result->netlist_verification;

    if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                     "NETLIST VERIFICATION\n"
                     "--------------------\n"
                     "Status: %s\n"
                     "FAIL: %zu  UNVERIFIED: %zu  WARNING: %zu\n",
                     copper_netlist_verify_status_name(vr->status),
                     vr->fail_count, vr->unverified_count, vr->warning_count)) {
      return NULL;
    }

    for (size_t i = 0u; i < vr->issue_count; ++i) {
      const CopperNetlistVerifyIssue *issue = &vr->issues[i];

      if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                       "[%s] %s (%s) ref=%s pin=%s net=%s: %s\n",
                       copper_netlist_verify_severity_name(issue->severity),
                       issue->rule_id ? issue->rule_id : "(unknown)",
                       issue->reason_code ? issue->reason_code : "(none)",
                       issue->reference ? issue->reference : "-",
                       issue->pin ? issue->pin : "-",
                       issue->net ? issue->net : "-",
                       issue->message ? issue->message : "(no message)")) {
        return NULL;
      }
    }

    if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used, "\n")) {
      return NULL;
    }
  }

  if (result->companion_verification_available) {
    const PartCompanionVerifyResult *cr = &result->companion_verification;

    if (!append_text(
            buffer, PIPELINE_TEXT_CAPACITY, &used,

            "COMPANION REQUIREMENTS\n"
            "----------------------\n"

            "Status: %s\n"
            "Connectivity passed: %s\n"
            "Placement verified: %s\n"

            "Satisfied: %zu\n"
            "Missing: %zu\n"
            "Unverified: %zu\n"
            "Placement pending: %zu\n\n",

            part_companion_verify_status_name(cr->status),

            cr->connectivity_passed ? "YES" : "NO",

            cr->placement_verified ? "YES" : "NO",

            cr->satisfied_requirement_count, cr->missing_requirement_count,
            cr->unverified_requirement_count, cr->placement_pending_count))
      return NULL;

    for (size_t i = 0; i < cr->issue_count; ++i) {
      const PartCompanionVerifyIssue *issue = &cr->issues[i];

      if (!append_text(
              buffer, PIPELINE_TEXT_CAPACITY, &used,

              "[%s] %s (%s)\n"
              "  Owner: %s\n"
              "  Requirement: %s\n"
              "  Companion: %s\n"
              "  Anchor pin: %s\n"
              "  Net: %s\n"
              "  Reason: %s\n\n",

              part_companion_issue_severity_name(issue->severity),

              issue->rule_id ? issue->rule_id : "-",

              issue->reason_code ? issue->reason_code : "-",

              issue->owner_reference ? issue->owner_reference : "-",

              issue->requirement_id ? issue->requirement_id : "-",

              issue->companion_reference ? issue->companion_reference : "-",

              issue->anchor_symbol_pin ? issue->anchor_symbol_pin : "-",

              issue->net ? issue->net : "-",

              issue->message ? issue->message : "-"))
        return NULL;
    }
  }

  if (result->engineering.simulation_attempted) {
    const MnaOperatingPoint *op = &result->engineering.operating_point;
    if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                     "MNA SOLVER\n----------\nStatus: %s\nIterations: %u\n"
                     "Scaled residual: %.17g\nMax delta V: %.17g V\n"
                     "gmin used: %.17g S\n\nNODE VOLTAGES\n-------------\n",
                     mna_status_name(result->engineering.simulation_status),
                     op->iterations, op->scaled_residual, op->max_delta_v,
                     op->gmin_used_s))
      return NULL;
    for (size_t ni = 0; ni < result->intent->net_count; ++ni) {
      uint32_t node = result->engineering.net_nodes != NULL
                          ? result->engineering.net_nodes[ni]
                          : UINT32_MAX;
      if (node < op->node_voltage_count) {
        if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                         "%-20s node=%u voltage=%.17g V\n",
                         result->intent->nets[ni].name
                             ? result->intent->nets[ni].name
                             : "(unnamed)",
                         node, op->node_voltages_v[node]))
          return NULL;
      }
    }
    if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                     "\nELEMENT CURRENTS\n----------------\n"))
      return NULL;
    for (size_t ei = 0; ei < result->engineering.circuit.element_count; ++ei) {
      double current =
          ei < op->element_current_count ? op->element_currents_a[ei] : NAN;
      if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                       "%-12s %-20s current=%.17g A\n",
                       result->engineering.circuit.elements[ei].reference
                           ? result->engineering.circuit.elements[ei].reference
                           : "(unnamed)",
                       circuit_element_kind_name(
                           result->engineering.circuit.elements[ei].kind),
                       current))
        return NULL;
    }
    if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used, "\n"))
      return NULL;
  }

  if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                   "REQUIREMENTS\n------------\n"))
    return NULL;
  if (result->requirement_count == 0u) {
    if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                     "No requirements supplied.\n"))
      return NULL;
  }
  for (size_t i = 0; i < result->requirement_count; ++i) {
    const CopperDesignPipelineRequirement *r = &result->requirements[i];
    if (!append_text(
            buffer, PIPELINE_TEXT_CAPACITY, &used,
            "%s | type=%s | net=%s | supported=%s | evaluated=%s | status=%s\n"
            "  target=%.17g V tolerance=%.17g V actual=%.17g V "
            "absolute_error=%.17g V\n",
            r->name ? r->name : "(unnamed)", r->type ? r->type : "(unknown)",
            r->net ? r->net : "(none)", r->supported ? "YES" : "NO",
            r->evaluated ? "YES" : "NO", r->passed ? "PASS" : "NOT_PASS",
            r->target_si, r->tolerance_si, r->actual_si, r->absolute_error_si))
      return NULL;
  }

  if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                   "\nPIPELINE ISSUES\n---------------\n"))
    return NULL;
  if (result->issue_count == 0u) {
    if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used,
                     "No pipeline issues recorded.\n"))
      return NULL;
  }
  for (size_t i = 0; i < result->issue_count; ++i) {
    const CopperDesignPipelineIssue *issue = &result->issues[i];
    if (!append_text(buffer, PIPELINE_TEXT_CAPACITY, &used, "[%s] %s %s: %s\n",
                     issue->severity == COPPER_PIPELINE_ISSUE_ERROR ? "ERROR"
                     : issue->severity == COPPER_PIPELINE_ISSUE_WARNING
                         ? "WARNING"
                         : "INFO",
                     issue->code ? issue->code : "UNKNOWN",
                     issue->reference ? issue->reference : "-",
                     issue->message ? issue->message : "(no message)"))
      return NULL;
  }
  if (out_length != NULL)
    *out_length = used;
  return buffer;
}
