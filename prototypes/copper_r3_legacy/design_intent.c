#include "design_intent.h"

#include <limits.h>
#include <string.h>

#define TOK_NONE COPPER_JSON_NO_TOKEN

static void intent_error(CopperDesignIntentError *e,
                         CopperDesignIntentStatus status, size_t item,
                         const char *field, const char *message) {
  if (!e)
    return;
  e->status = status;
  e->item_index = item;
  e->field = field;
  e->message = message;
}

static bool token_is(const CopperJsonDocument *d, size_t t,
                     CopperJsonType type) {
  return d && t != TOK_NONE && t < d->token_count && d->tokens[t].type == type;
}

static bool copy_string(Arena *arena, const CopperJsonDocument *d,
                        size_t object, const char *key, const char **out,
                        bool required, CopperDesignIntentError *error,
                        size_t item) {
  size_t t = copper_json_object_get(d, object, key);
  if (t == TOK_NONE) {
    if (required)
      intent_error(error, COPPER_INTENT_ERR_SCHEMA, item, key,
                   "required string field is missing");
    *out = NULL;
    return !required;
  }
  if (!token_is(d, t, COPPER_JSON_STRING)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, item, key,
                 "field must be a JSON string");
    return false;
  }
  if (!copper_json_token_string(d, t, arena, out)) {
    intent_error(error, COPPER_INTENT_ERR_MEMORY, item, key,
                 "unable to copy decoded string");
    return false;
  }
  if (required && (!*out || (*out)[0] == '\0')) {
    intent_error(error, COPPER_INTENT_ERR_SCHEMA, item, key,
                 "required string field must not be empty");
    return false;
  }
  return true;
}

static bool copy_optional_bool(const CopperJsonDocument *d, size_t object,
                               const char *key, bool *out,
                               CopperDesignIntentError *error, size_t item) {
  size_t t = copper_json_object_get(d, object, key);
  if (t == TOK_NONE)
    return true;
  if (!copper_json_token_bool(d, t, out)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, item, key,
                 "field must be a JSON boolean");
    return false;
  }
  return true;
}

static bool copy_u32(const CopperJsonDocument *d, size_t object,
                     const char *key, uint32_t *out, bool required,
                     CopperDesignIntentError *error, size_t item) {
  size_t t = copper_json_object_get(d, object, key);
  if (t == TOK_NONE) {
    if (required)
      intent_error(error, COPPER_INTENT_ERR_SCHEMA, item, key,
                   "required integer field is missing");
    return !required;
  }
  int64_t value;
  if (!copper_json_token_i64(d, t, &value)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, item, key,
                 "field must be an integer");
    return false;
  }
  if (value < 0 || (uint64_t)value > UINT32_MAX) {
    intent_error(error, COPPER_INTENT_ERR_RANGE, item, key,
                 "integer field is outside uint32 range");
    return false;
  }
  *out = (uint32_t)value;
  return true;
}

static bool copy_mm(const CopperJsonDocument *d, size_t object, const char *key,
                    int64_t *out, CopperDesignIntentError *error, size_t item) {
  size_t t = copper_json_object_get(d, object, key);
  if (t == TOK_NONE)
    return true;
  if (!copper_json_token_scaled_i64(d, t, INT64_C(1000000), out)) {
    intent_error(
        error, COPPER_INTENT_ERR_RANGE, item, key,
        "millimetre value cannot be represented exactly in nanometres");
    return false;
  }
  if (*out < 0) {
    intent_error(error, COPPER_INTENT_ERR_RANGE, item, key,
                 "dimension must be non-negative");
    return false;
  }
  return true;
}

static bool copy_optional(const CopperJsonDocument *d, size_t object,
                          const char *key, Arena *arena, const char **out,
                          CopperDesignIntentError *error, size_t item) {
  return copy_string(arena, d, object, key, out, false, error, item);
}

static bool copy_scalar_optional(const CopperJsonDocument *d, size_t object,
                                 const char *key, Arena *arena,
                                 const char **out,
                                 CopperDesignIntentError *error, size_t item) {
  size_t token = copper_json_object_get(d, object, key);
  if (token == TOK_NONE) {
    *out = NULL;
    return true;
  }
  if (d->tokens[token].type == COPPER_JSON_STRING)
    return copper_json_token_string(d, token, arena, out);
  if (d->tokens[token].type == COPPER_JSON_NUMBER) {
    size_t length = d->tokens[token].end - d->tokens[token].start;
    char *copy = (char *)arena_alloc(arena, length + 1u);
    if (!copy) {
      intent_error(error, COPPER_INTENT_ERR_MEMORY, item, key,
                   "unable to copy scalar field");
      return false;
    }
    memcpy(copy, d->source + d->tokens[token].start, length);
    copy[length] = '\0';
    *out = copy;
    return true;
  }
  intent_error(error, COPPER_INTENT_ERR_TYPE, item, key,
               "field must be a string or number");
  return false;
}

static bool object_has_only_fields(const CopperJsonDocument *d, size_t object,
                                   const char *const *keys, size_t key_count,
                                   const char *field, size_t item,
                                   CopperDesignIntentError *error) {
  if (copper_json_object_keys_allowed(d, object, keys, key_count))
    return true;
  intent_error(
      error, COPPER_INTENT_ERR_SCHEMA, item, field,
      "object contains a property not defined by this intent schema version");
  return false;
}

static PartRatingName parse_rating_name(const char *s) {
  for (int i = 1; i <= PART_RATING_TEMPERATURE; ++i)
    if (strcmp(s, part_rating_name((PartRatingName)i)) == 0)
      return (PartRatingName)i;
  return PART_RATING_INVALID;
}
static PartRatingBound parse_rating_bound(const char *s) {
  for (int i = 1; i <= PART_BOUND_MAXIMUM; ++i)
    if (strcmp(s, part_rating_bound_name((PartRatingBound)i)) == 0)
      return (PartRatingBound)i;
  return PART_BOUND_INVALID;
}
static PartRatingUnit parse_rating_unit(const char *s) {
  for (int i = 1; i <= PART_UNIT_MC; ++i)
    if (strcmp(s, part_rating_unit_name((PartRatingUnit)i)) == 0)
      return (PartRatingUnit)i;
  return PART_UNIT_INVALID;
}

static bool parse_rating_constraint(Arena *arena, const CopperJsonDocument *d,
                                    size_t object, size_t index,
                                    CopperIntentRatingConstraint *r,
                                    CopperDesignIntentError *error) {
  const char *name = NULL, *bound = NULL, *unit = NULL;
  memset(r, 0, sizeof(*r));
  r->required = true;
  static const char *const keys[] = {
      "name", "bound", "unit", "minimum_value", "maximum_value", "required"};
  if (!token_is(d, object, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "rating_constraints",
                 "each rating constraint must be an object");
    return false;
  }
  if (!object_has_only_fields(d, object, keys, sizeof(keys) / sizeof(keys[0]),
                              "rating_constraints", index, error))
    return false;
  if (!copy_string(arena, d, object, "name", &name, true, error, index) ||
      !copy_string(arena, d, object, "bound", &bound, true, error, index) ||
      !copy_string(arena, d, object, "unit", &unit, true, error, index))
    return false;
  r->name = parse_rating_name(name);
  r->bound = parse_rating_bound(bound);
  r->unit = parse_rating_unit(unit);
  if (r->name == PART_RATING_INVALID || r->bound == PART_BOUND_INVALID ||
      r->unit == PART_UNIT_INVALID) {
    intent_error(error, COPPER_INTENT_ERR_RANGE, index, "rating_constraints",
                 "unknown rating name, bound or unit");
    return false;
  }
  size_t minimum = copper_json_object_get(d, object, "minimum_value");
  size_t maximum = copper_json_object_get(d, object, "maximum_value");
  if (minimum == TOK_NONE && maximum == TOK_NONE) {
    intent_error(
        error, COPPER_INTENT_ERR_SCHEMA, index, "rating_constraints",
        "a rating constraint must provide minimum_value or maximum_value");
    return false;
  }
  if (minimum != TOK_NONE &&
      !copper_json_token_i64(d, minimum, &r->minimum_value)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "minimum_value",
                 "minimum_value must be an integer");
    return false;
  }
  if (maximum != TOK_NONE &&
      !copper_json_token_i64(d, maximum, &r->maximum_value)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "maximum_value",
                 "maximum_value must be an integer");
    return false;
  }
  if (r->minimum_value < 0 || r->maximum_value < 0 ||
      (r->minimum_value && r->maximum_value &&
       r->minimum_value > r->maximum_value)) {
    intent_error(error, COPPER_INTENT_ERR_RANGE, index, "rating_constraints",
                 "rating range is invalid");
    return false;
  }
  return copy_optional_bool(d, object, "required", &r->required, error, index);
}

static PartKind parse_part_kind(const char *s) {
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

static void dfm_defaults(CopperIntentDfm *d) {
  memset(d, 0, sizeof(*d));
  /* Profile defaults are supplied by the selected .rules data file. */
  d->profile_id = NULL;
  d->fabricator = NULL;
  d->board_type = NULL;
  d->material = NULL;
  d->layer_count = 0u;
  d->copper_oz_x10 = 0u;
  d->board_thickness_nm = 0;
  d->preferred_track_width_nm = 0;
  d->preferred_clearance_nm = 0;
  d->preferred_via_diameter_nm = 0;
  d->preferred_via_drill_nm = 0;
  d->min_board_dimension_nm = 0;
  d->min_board_thickness_nm = 0;
  d->max_board_thickness_nm = 0;
  d->edge_type = NULL;
  d->soldermask_color = NULL;
  d->mask_color_class = NULL;
  d->source = COPPER_INTENT_DFM_DEFAULT_PROFILE;
  d->profile_capabilities_applicable = false;
  d->check_same_net_clearance = false;
  d->defaulted_fields =
      COPPER_DFM_DEFAULT_PROFILE | COPPER_DFM_DEFAULT_FABRICATOR |
      COPPER_DFM_DEFAULT_BOARD_TYPE | COPPER_DFM_DEFAULT_LAYER_COUNT |
      COPPER_DFM_DEFAULT_COPPER_WEIGHT | COPPER_DFM_DEFAULT_THICKNESS |
      COPPER_DFM_DEFAULT_EDGE_TYPE | COPPER_DFM_DEFAULT_MASK_COLOR |
      COPPER_DFM_DEFAULT_RULES | COPPER_DFM_DEFAULT_MATERIAL;
  d->source_url =
      NULL; /* Provenance is assigned only after a real ruleset is loaded. */
  d->retrieved = NULL;
}

static bool parse_component(Arena *arena, const CopperJsonDocument *d,
                            size_t object, size_t index,
                            CopperIntentComponent *c,
                            CopperDesignIntentError *error) {
  static const char *const keys[] = {"reference",
                                     "uuid",
                                     "value",
                                     "part_id",
                                     "kind",
                                     "manufacturer",
                                     "mpn",
                                     "package",
                                     "symbol_id",
                                     "footprint_id",
                                     "model_id",
                                     "description",
                                     "query",
                                     "rating_constraints",
                                     "require_verified_identity"};
  memset(c, 0, sizeof(*c));
  if (!token_is(d, object, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "components",
                 "each component must be a JSON object");
    return false;
  }
  if (!object_has_only_fields(d, object, keys, sizeof(keys) / sizeof(keys[0]),
                              "components", index, error))
    return false;
  if (!copy_string(arena, d, object, "reference", &c->reference, true, error,
                   index) ||
      !copy_optional(d, object, "uuid", arena, &c->uuid, error, index) ||
      !copy_scalar_optional(d, object, "value", arena, &c->value, error,
                            index) ||
      !copy_optional(d, object, "part_id", arena, &c->part_id, error, index) ||
      !copy_optional(d, object, "kind", arena, &c->kind, error, index) ||
      !copy_optional(d, object, "manufacturer", arena, &c->manufacturer, error,
                     index) ||
      !copy_optional(d, object, "mpn", arena, &c->mpn, error, index) ||
      !copy_optional(d, object, "package", arena, &c->package, error, index) ||
      !copy_optional(d, object, "symbol_id", arena, &c->symbol_id, error,
                     index) ||
      !copy_optional(d, object, "footprint_id", arena, &c->footprint_id, error,
                     index) ||
      !copy_optional(d, object, "model_id", arena, &c->model_id, error,
                     index) ||
      !copy_optional(d, object, "description", arena, &c->description, error,
                     index) ||
      !copy_optional(d, object, "query", arena, &c->search_text, error,
                     index) ||
      !copy_optional_bool(d, object, "require_verified_identity",
                          &c->require_verified_identity, error, index))
    return false;
  if (c->kind && parse_part_kind(c->kind) == PART_KIND_INVALID) {
    intent_error(error, COPPER_INTENT_ERR_RANGE, index, "kind",
                 "unsupported component kind");
    return false;
  }
  size_t ratings = copper_json_object_get(d, object, "rating_constraints");
  if (ratings != TOK_NONE) {
    if (!token_is(d, ratings, COPPER_JSON_ARRAY)) {
      intent_error(error, COPPER_INTENT_ERR_TYPE, index, "rating_constraints",
                   "rating_constraints must be an array");
      return false;
    }
    c->rating_constraint_count = d->tokens[ratings].child_count;
    c->rating_constraints =
        c->rating_constraint_count
            ? (CopperIntentRatingConstraint *)arena_alloc_array(
                  arena, sizeof(*c->rating_constraints),
                  c->rating_constraint_count)
            : NULL;
    if (c->rating_constraint_count && !c->rating_constraints) {
      intent_error(error, COPPER_INTENT_ERR_MEMORY, index, "rating_constraints",
                   "unable to allocate rating constraints");
      return false;
    }
    for (size_t i = 0; i < c->rating_constraint_count; ++i)
      if (!parse_rating_constraint(arena, d,
                                   copper_json_array_at(d, ratings, i), i,
                                   &c->rating_constraints[i], error))
        return false;
  }
  return true;
}

static bool string_is_one_of(const char *value, const char *const *allowed,
                             size_t allowed_count) {
  if (!value)
    return false;

  for (size_t i = 0u; i < allowed_count; ++i) {
    if (strcmp(value, allowed[i]) == 0)
      return true;
  }

  return false;
}

static bool parse_net_source(Arena *arena, const CopperJsonDocument *d,
                             size_t object, size_t index, CopperIntentNet *net,
                             CopperDesignIntentError *error) {
  static const char *const keys[] = {"kind", "reference", "pin",
                                     "user_confirmed", "description"};

  static const char *const allowed_kinds[] = {"external_power",
                                              "external_signal"};

  if (!token_is(d, object, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "nets.source",
                 "source must be a JSON object");
    return false;
  }

  if (!object_has_only_fields(d, object, keys, sizeof(keys) / sizeof(keys[0]),
                              "nets.source", index, error))
    return false;

  if (!copy_string(arena, d, object, "kind", &net->source_kind, true, error,
                   index) ||
      !copy_string(arena, d, object, "reference", &net->source_reference, true,
                   error, index) ||
      !copy_string(arena, d, object, "pin", &net->source_pin, true, error,
                   index) ||
      !copy_optional(d, object, "description", arena, &net->source_description,
                     error, index))
    return false;

  if (!string_is_one_of(net->source_kind, allowed_kinds,
                        sizeof(allowed_kinds) / sizeof(allowed_kinds[0]))) {
    intent_error(error, COPPER_INTENT_ERR_RANGE, index, "nets.source.kind",
                 "unsupported external source kind");
    return false;
  }

  size_t confirmed_token = copper_json_object_get(d, object, "user_confirmed");

  if (confirmed_token == TOK_NONE) {
    intent_error(error, COPPER_INTENT_ERR_SCHEMA, index,
                 "nets.source.user_confirmed",
                 "user_confirmed must be explicitly provided");
    return false;
  }

  bool requested_confirmation = false;
  if (!copper_json_token_bool(d, confirmed_token,
                              &requested_confirmation)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index,
                 "nets.source.user_confirmed",
                 "user_confirmed must be a JSON boolean");
    return false;
  }
  if (requested_confirmation) {
    intent_error(error, COPPER_INTENT_ERR_CONFLICT, index,
                 "nets.source.user_confirmed",
                 "JSON cannot assert trusted user confirmation; use the typed confirmation API after user approval");
    return false;
  }
  net->source_user_confirmed = false;
  net->has_source = true;
  return true;
}

static bool parse_net(Arena *arena, const CopperJsonDocument *d, size_t object,
                      size_t index, CopperIntentNet *n,
                      CopperDesignIntentError *error) {
  static const char *const keys[] = {"name", "code", "net_class", "purpose",
                                     "source"};

  static const char *const allowed_purposes[] = {
      "power",   "ground", "signal",      "analog",
      "digital", "clock",  "differential"};

  memset(n, 0, sizeof(*n));

  if (!token_is(d, object, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "nets",
                 "each net must be a JSON object");
    return false;
  }

  if (!object_has_only_fields(d, object, keys, sizeof(keys) / sizeof(keys[0]),
                              "nets", index, error))
    return false;

  if (!copy_string(arena, d, object, "name", &n->name, true, error, index) ||
      !copy_optional(d, object, "code", arena, &n->code, error, index) ||
      !copy_optional(d, object, "net_class", arena, &n->net_class, error,
                     index) ||
      !copy_optional(d, object, "purpose", arena, &n->purpose, error, index))
    return false;

  if (n->purpose && !string_is_one_of(n->purpose, allowed_purposes,
                                      sizeof(allowed_purposes) /
                                          sizeof(allowed_purposes[0]))) {

    intent_error(error, COPPER_INTENT_ERR_RANGE, index, "nets.purpose",
                 "unsupported net purpose");
    return false;
  }

  size_t source_token = copper_json_object_get(d, object, "source");

  if (source_token != TOK_NONE) {
    if (!parse_net_source(arena, d, source_token, index, n, error))
      return false;
  }

  return true;
}

static bool validate_net_sources(const CopperDesignIntent *intent,
                                 CopperDesignIntentError *error) {
  if (!intent || (intent->net_count && !intent->nets) ||
      (intent->connection_count && !intent->connections) ||
      (intent->component_count && !intent->components))
    return false;

  for (size_t ni = 0u; ni < intent->net_count; ++ni) {
    const CopperIntentNet *net = &intent->nets[ni];
    if (!net->has_source)
      continue;

    if (!net->name || !net->source_reference || !net->source_pin ||
        !net->source_reference[0] || !net->source_pin[0]) {
      intent_error(error, COPPER_INTENT_ERR_SCHEMA, ni, "nets.source",
                   "external source requires a net, reference and pin");
      return false;
    }

    size_t component_matches = 0u;
    for (size_t ci = 0; ci < intent->component_count; ++ci) {
      const CopperIntentComponent *component = &intent->components[ci];
      if (component->reference &&
          strcmp(component->reference, net->source_reference) == 0)
        ++component_matches;
    }
    if (component_matches != 1u) {
      intent_error(error, COPPER_INTENT_ERR_CONFLICT, ni, "nets.source.reference",
                   "external source reference must identify exactly one component");
      return false;
    }

    size_t pin_matches = 0u;
    for (size_t ci = 0u; ci < intent->connection_count; ++ci) {
      const CopperIntentConnection *connection = &intent->connections[ci];
      if (!connection->reference || !connection->pin || !connection->net)
        continue;
      if (strcmp(connection->reference, net->source_reference) != 0 ||
          strcmp(connection->pin, net->source_pin) != 0)
        continue;
      ++pin_matches;
      if (strcmp(connection->net, net->name) != 0) {
        intent_error(error, COPPER_INTENT_ERR_CONFLICT, ni, "nets.source",
                     "declared source pin belongs to a different net");
        return false;
      }
    }
    if (pin_matches != 1u) {
      intent_error(error, COPPER_INTENT_ERR_CONFLICT, ni, "nets.source",
                   "declared source pin must appear exactly once in connections on the same net");
      return false;
    }
  }
  return true;
}

bool copper_design_intent_confirm_external_source(
    CopperDesignIntent *intent, const char *net_name,
    const char *reference, const char *pin) {
  if (!intent || !net_name || !reference || !pin ||
      (intent->net_count && !intent->nets) ||
      (intent->component_count && !intent->components) ||
      (intent->connection_count && !intent->connections))
    return false;

  CopperIntentNet *target = NULL;
  for (size_t i = 0; i < intent->net_count; ++i) {
    CopperIntentNet *net = &intent->nets[i];
    if (!net->name || strcmp(net->name, net_name) != 0)
      continue;
    if (target)
      return false;
    target = net;
  }
  if (!target || !target->has_source || target->source_user_confirmed ||
      !target->source_reference || !target->source_pin ||
      strcmp(target->source_reference, reference) != 0 ||
      strcmp(target->source_pin, pin) != 0)
    return false;

  size_t component_matches = 0u;
  for (size_t i = 0; i < intent->component_count; ++i) {
    const CopperIntentComponent *component = &intent->components[i];
    if (component->reference &&
        strcmp(component->reference, reference) == 0)
      ++component_matches;
  }
  if (component_matches != 1u)
    return false;

  size_t connection_matches = 0u;
  for (size_t i = 0; i < intent->connection_count; ++i) {
    const CopperIntentConnection *connection = &intent->connections[i];
    if (!connection->reference || !connection->pin || !connection->net)
      return false;
    if (strcmp(connection->reference, reference) != 0 ||
        strcmp(connection->pin, pin) != 0)
      continue;
    if (strcmp(connection->net, net_name) != 0)
      return false;
    ++connection_matches;
  }
  if (connection_matches != 1u)
    return false;

  target->source_user_confirmed = true;
  return true;
}

static bool parse_connection(Arena *arena, const CopperJsonDocument *d,
                             size_t object, size_t index,
                             CopperIntentConnection *c,
                             CopperDesignIntentError *error) {
  static const char *const keys[] = {"reference", "pin", "net"};
  memset(c, 0, sizeof(*c));
  if (!token_is(d, object, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "connections",
                 "each connection must be a JSON object");
    return false;
  }
  if (!object_has_only_fields(d, object, keys, sizeof(keys) / sizeof(keys[0]),
                              "connections", index, error))
    return false;
  return copy_string(arena, d, object, "reference", &c->reference, true, error,
                     index) &&
         copy_string(arena, d, object, "pin", &c->pin, true, error, index) &&
         copy_string(arena, d, object, "net", &c->net, true, error, index);
}

static bool parse_no_connect(Arena *arena, const CopperJsonDocument *d,
                             size_t object, size_t index,
                             CopperIntentNoConnect *nc,
                             CopperDesignIntentError *error) {
  static const char *const keys[] = {"reference", "pin"};
  memset(nc, 0, sizeof(*nc));
  if (!token_is(d, object, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "no_connects",
                 "each no-connect declaration must be a JSON object");
    return false;
  }
  if (!object_has_only_fields(d, object, keys, sizeof(keys) / sizeof(keys[0]),
                              "no_connects", index, error))
    return false;
  return copy_string(arena, d, object, "reference", &nc->reference, true, error,
                     index) &&
         copy_string(arena, d, object, "pin", &nc->pin, true, error, index);
}

static bool parse_requirement(Arena *arena, const CopperJsonDocument *d,
                              size_t object, size_t index,
                              CopperIntentRequirement *r,
                              CopperDesignIntentError *error) {
  static const char *const keys[] = {
      "type", "name", "net", "target", "unit", "tolerance", "description"};
  memset(r, 0, sizeof(*r));
  if (!token_is(d, object, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, index, "requirements",
                 "each requirement must be a JSON object");
    return false;
  }
  if (!object_has_only_fields(d, object, keys, sizeof(keys) / sizeof(keys[0]),
                              "requirements", index, error))
    return false;
  return copy_string(arena, d, object, "type", &r->type, true, error, index) &&
         copy_optional(d, object, "name", arena, &r->name, error, index) &&
         copy_optional(d, object, "net", arena, &r->net, error, index) &&
         copy_scalar_optional(d, object, "target", arena, &r->target, error,
                              index) &&
         copy_optional(d, object, "unit", arena, &r->unit, error, index) &&
         copy_scalar_optional(d, object, "tolerance", arena, &r->tolerance,
                              error, index) &&
         copy_optional(d, object, "description", arena, &r->description, error,
                       index);
}

static bool apply_dfm(Arena *arena, const CopperJsonDocument *d, size_t object,
                      CopperDesignIntent *intent,
                      CopperDesignIntentError *error) {
  static const char *const keys[] = {"profile_id",
                                     "fabricator",
                                     "board_type",
                                     "material",
                                     "layer_count",
                                     "copper_oz",
                                     "board_thickness_mm",
                                     "edge_type",
                                     "soldermask_color",
                                     "preferred_track_width_mm",
                                     "preferred_clearance_mm",
                                     "preferred_via_diameter_mm",
                                     "preferred_via_drill_mm",
                                     "min_board_dimension_mm",
                                     "min_board_thickness_mm",
                                     "max_board_thickness_mm",
                                     "min_track_width_mm",
                                     "min_clearance_mm",
                                     "min_drill_mm",
                                     "min_via_diameter_mm",
                                     "min_via_drill_mm",
                                     "min_pth_annular_ring_mm",
                                     "min_via_annular_ring_mm",
                                     "min_npth_drill_mm",
                                     "min_hole_to_hole_via_mm",
                                     "min_hole_to_hole_pad_mm",
                                     "min_smd_pad_size_mm",
                                     "min_pad_to_pad_diffnet_mm",
                                     "min_pad_to_track_mm",
                                     "min_viahole_to_track_mm",
                                     "min_pth_to_track_mm",
                                     "min_npth_to_track_mm",
                                     "min_plated_slot_width_mm",
                                     "min_unplated_slot_width_mm",
                                     "min_mask_opening_to_trace_mm",
                                     "recommended_npth_pad_ring_mm",
                                     "min_copper_to_edge_mm",
                                     "min_soldermask_bridge_mm",
                                     "min_silkscreen_line_mm",
                                     "min_silkscreen_text_height_mm",
                                     "min_silkscreen_to_pad_mm",
                                     "check_same_net_clearance"};
  CopperIntentDfm *f = &intent->dfm;
  dfm_defaults(f);
  if (object == TOK_NONE) {
    intent->dfm_was_supplied = false;
    return true;
  }
  if (!token_is(d, object, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_TYPE, SIZE_MAX, "dfm",
                 "dfm must be a JSON object");
    return false;
  }
  if (!object_has_only_fields(d, object, keys, sizeof(keys) / sizeof(keys[0]),
                              "dfm", SIZE_MAX, error))
    return false;
  intent->dfm_was_supplied = true;
  uint32_t missing = f->defaulted_fields;
#define OVERRIDE_STR(field, key, bit)                                          \
  do {                                                                         \
    const char *v = NULL;                                                      \
    if (!copy_optional(d, object, key, arena, &v, error, SIZE_MAX))            \
      return false;                                                            \
    if (v) {                                                                   \
      f->field = v;                                                            \
      missing &= ~(bit);                                                       \
    }                                                                          \
  } while (0)
  OVERRIDE_STR(profile_id, "profile_id", COPPER_DFM_DEFAULT_PROFILE);
  OVERRIDE_STR(fabricator, "fabricator", COPPER_DFM_DEFAULT_FABRICATOR);
  OVERRIDE_STR(board_type, "board_type", COPPER_DFM_DEFAULT_BOARD_TYPE);
  OVERRIDE_STR(material, "material", COPPER_DFM_DEFAULT_MATERIAL);
  OVERRIDE_STR(edge_type, "edge_type", COPPER_DFM_DEFAULT_EDGE_TYPE);
  OVERRIDE_STR(soldermask_color, "soldermask_color",
               COPPER_DFM_DEFAULT_MASK_COLOR);
#undef OVERRIDE_STR
  size_t layers = copper_json_object_get(d, object, "layer_count");
  if (layers != TOK_NONE) {
    if (!copy_u32(d, object, "layer_count", &f->layer_count, true, error,
                  SIZE_MAX) ||
        f->layer_count == 0u)
      return false;
    missing &= ~COPPER_DFM_DEFAULT_LAYER_COUNT;
  }
  size_t copper = copper_json_object_get(d, object, "copper_oz");
  if (copper != TOK_NONE) {
    int64_t x10 = 0;
    if (!copper_json_token_scaled_i64(d, copper, 10, &x10) || x10 <= 0 ||
        x10 > UINT32_MAX) {
      intent_error(error, COPPER_INTENT_ERR_RANGE, SIZE_MAX, "copper_oz",
                   "copper_oz must be a positive decimal with at most one "
                   "fractional digit");
      return false;
    }
    f->copper_oz_x10 = (uint32_t)x10;
    missing &= ~COPPER_DFM_DEFAULT_COPPER_WEIGHT;
  }
  size_t thick = copper_json_object_get(d, object, "board_thickness_mm");
  if (thick != TOK_NONE) {
    if (!copy_mm(d, object, "board_thickness_mm", &f->board_thickness_nm, error,
                 SIZE_MAX) ||
        f->board_thickness_nm <= 0)
      return false;
    missing &= ~COPPER_DFM_DEFAULT_THICKNESS;
  }
#define OVERRIDE_MM(field, key)                                                \
  do {                                                                         \
    size_t t = copper_json_object_get(d, object, key);                         \
    if (t != TOK_NONE && !copy_mm(d, object, key, &f->field, error, SIZE_MAX)) \
      return false;                                                            \
  } while (0)
  OVERRIDE_MM(preferred_track_width_nm, "preferred_track_width_mm");
  OVERRIDE_MM(preferred_clearance_nm, "preferred_clearance_mm");
  OVERRIDE_MM(preferred_via_diameter_nm, "preferred_via_diameter_mm");
  OVERRIDE_MM(preferred_via_drill_nm, "preferred_via_drill_mm");
  OVERRIDE_MM(min_board_dimension_nm, "min_board_dimension_mm");
  OVERRIDE_MM(min_board_thickness_nm, "min_board_thickness_mm");
  OVERRIDE_MM(max_board_thickness_nm, "max_board_thickness_mm");
  OVERRIDE_MM(min_track_width_nm, "min_track_width_mm");
  OVERRIDE_MM(min_clearance_nm, "min_clearance_mm");
  OVERRIDE_MM(min_drill_nm, "min_drill_mm");
  OVERRIDE_MM(min_via_diameter_nm, "min_via_diameter_mm");
  OVERRIDE_MM(min_via_drill_nm, "min_via_drill_mm");
  OVERRIDE_MM(min_pth_annular_ring_nm, "min_pth_annular_ring_mm");
  OVERRIDE_MM(min_via_annular_ring_nm, "min_via_annular_ring_mm");
  OVERRIDE_MM(min_npth_drill_nm, "min_npth_drill_mm");
  OVERRIDE_MM(min_hole_to_hole_via_nm, "min_hole_to_hole_via_mm");
  OVERRIDE_MM(min_hole_to_hole_pad_nm, "min_hole_to_hole_pad_mm");
  OVERRIDE_MM(min_smd_pad_size_nm, "min_smd_pad_size_mm");
  OVERRIDE_MM(min_pad_to_pad_diffnet_nm, "min_pad_to_pad_diffnet_mm");
  OVERRIDE_MM(min_pad_to_track_nm, "min_pad_to_track_mm");
  OVERRIDE_MM(min_viahole_to_track_nm, "min_viahole_to_track_mm");
  OVERRIDE_MM(min_pth_to_track_nm, "min_pth_to_track_mm");
  OVERRIDE_MM(min_npth_to_track_nm, "min_npth_to_track_mm");
  OVERRIDE_MM(min_plated_slot_width_nm, "min_plated_slot_width_mm");
  OVERRIDE_MM(min_unplated_slot_width_nm, "min_unplated_slot_width_mm");
  OVERRIDE_MM(min_mask_opening_to_trace_nm, "min_mask_opening_to_trace_mm");
  OVERRIDE_MM(recommended_npth_pad_ring_nm, "recommended_npth_pad_ring_mm");
  OVERRIDE_MM(min_copper_to_edge_nm, "min_copper_to_edge_mm");
  OVERRIDE_MM(min_soldermask_bridge_nm, "min_soldermask_bridge_mm");
  OVERRIDE_MM(min_silkscreen_line_nm, "min_silkscreen_line_mm");
  OVERRIDE_MM(min_silkscreen_text_height_nm, "min_silkscreen_text_height_mm");
  OVERRIDE_MM(min_silkscreen_to_pad_nm, "min_silkscreen_to_pad_mm");
#undef OVERRIDE_MM
  if (f->soldermask_color) {
    if (!strcmp(f->soldermask_color, "black") ||
        !strcmp(f->soldermask_color, "white"))
      f->mask_color_class = "black_white";
    else
      f->mask_color_class = "standard";
  }
  if (!copy_optional_bool(d, object, "check_same_net_clearance",
                          &f->check_same_net_clearance, error, SIZE_MAX))
    return false;
  f->profile_capabilities_applicable =
      false; /* true only after matching rule data is applied */
  f->source = missing == 0u ? COPPER_INTENT_DFM_EXPLICIT
                            : COPPER_INTENT_DFM_MERGED_DEFAULTS;
  f->defaulted_fields = missing;
  return true;
}

static const FabRule *select_single_rule(const FabRuleSet *rules,
                                         const CopperIntentDfm *dfm,
                                         const char *kind) {
  const FabRule *matches[128];
  size_t count = 0;
  if (fab_rules_select_ex(rules, kind, dfm->layer_count, dfm->copper_oz_x10,
                          dfm->edge_type, dfm->mask_color_class, matches,
                          sizeof(matches) / sizeof(matches[0]),
                          &count) != FAB_OK ||
      count != 1u)
    return NULL;
  return matches[0];
}

CopperDesignIntentStatus
copper_design_intent_apply_fab_rules(CopperDesignIntent *intent,
                                     const FabRuleSet *rules,
                                     CopperDesignIntentError *error) {
  if (error)
    memset(error, 0, sizeof(*error));
  if (!intent || !rules || !rules->rules || rules->rule_count == 0u) {
    intent_error(error, COPPER_INTENT_ERR_ARGUMENT, SIZE_MAX, "dfm.rules",
                 "intent and a loaded fabrication ruleset are required");
    return COPPER_INTENT_ERR_ARGUMENT;
  }
  CopperIntentDfm candidate = intent->dfm;
  CopperIntentDfm *d = &candidate;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_PROFILE) && !d->profile_id)
    d->profile_id = rules->ruleset;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_FABRICATOR) && !d->fabricator)
    d->fabricator = rules->fabricator;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_BOARD_TYPE) && !d->board_type)
    d->board_type = rules->board_type;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_MATERIAL) && !d->material)
    d->material = rules->material;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_LAYER_COUNT) &&
      d->layer_count == 0u)
    d->layer_count = rules->default_layers;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_COPPER_WEIGHT) &&
      d->copper_oz_x10 == 0u)
    d->copper_oz_x10 = rules->default_copper_oz_x10;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_THICKNESS) &&
      d->board_thickness_nm == 0)
    d->board_thickness_nm = rules->default_board_thickness_nm;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_EDGE_TYPE) && !d->edge_type)
    d->edge_type = rules->default_edge;
  if ((d->defaulted_fields & COPPER_DFM_DEFAULT_MASK_COLOR) &&
      !d->soldermask_color)
    d->soldermask_color = rules->default_mask_color;
  if (!d->preferred_track_width_nm)
    d->preferred_track_width_nm = rules->preferred_track_width_nm;
  if (!d->preferred_clearance_nm)
    d->preferred_clearance_nm = rules->preferred_clearance_nm;
  if (!d->preferred_via_diameter_nm)
    d->preferred_via_diameter_nm = rules->preferred_via_diameter_nm;
  if (!d->preferred_via_drill_nm)
    d->preferred_via_drill_nm = rules->preferred_via_drill_nm;
  if (d->soldermask_color) {
    d->mask_color_class = (!strcmp(d->soldermask_color, "black") ||
                           !strcmp(d->soldermask_color, "white"))
                              ? "black_white"
                              : "standard";
  }
  if (!d->profile_id || !d->fabricator || !rules->ruleset ||
      strcmp(rules->ruleset, d->profile_id) != 0 || !rules->fabricator ||
      strcmp(rules->fabricator, d->fabricator) != 0 ||
      (rules->board_type &&
       (!d->board_type || strcmp(rules->board_type, d->board_type) != 0)) ||
      (rules->material &&
       (!d->material || strcmp(rules->material, d->material) != 0)) ||
      d->layer_count == 0u || d->copper_oz_x10 == 0u || !d->edge_type ||
      !d->mask_color_class) {
    intent_error(error, COPPER_INTENT_ERR_SCHEMA, SIZE_MAX, "dfm.profile_id",
                 "fabrication ruleset identity or board configuration does not "
                 "match the requested profile");
    return COPPER_INTENT_ERR_SCHEMA;
  }
  const struct RuleMap {
    const char *kind;
    int64_t *field;
    FabSeverity severity;
  } map[] = {
      {"min_track_width", &d->min_track_width_nm, FAB_SEV_REQUIRED},
      {"min_clearance_copper", &d->min_clearance_nm, FAB_SEV_REQUIRED},
      {"min_drill", &d->min_drill_nm, FAB_SEV_REQUIRED},
      {"min_via_diameter", &d->min_via_diameter_nm, FAB_SEV_REQUIRED},
      {"min_via_drill", &d->min_via_drill_nm, FAB_SEV_REQUIRED},
      {"min_annular_ring", &d->min_pth_annular_ring_nm, FAB_SEV_REQUIRED},
      {"min_via_annular_ring", &d->min_via_annular_ring_nm, FAB_SEV_REQUIRED},
      {"min_npth_drill", &d->min_npth_drill_nm, FAB_SEV_REQUIRED},
      {"min_hole_to_hole_via", &d->min_hole_to_hole_via_nm, FAB_SEV_REQUIRED},
      {"min_hole_to_hole_pad", &d->min_hole_to_hole_pad_nm, FAB_SEV_REQUIRED},
      {"min_smd_pad_size", &d->min_smd_pad_size_nm, FAB_SEV_REQUIRED},
      {"min_pad_to_pad_diffnet", &d->min_pad_to_pad_diffnet_nm,
       FAB_SEV_REQUIRED},
      {"min_pad_to_track", &d->min_pad_to_track_nm, FAB_SEV_REQUIRED},
      {"min_viahole_to_track", &d->min_viahole_to_track_nm, FAB_SEV_REQUIRED},
      {"min_pth_to_track", &d->min_pth_to_track_nm, FAB_SEV_REQUIRED},
      {"min_npth_to_track", &d->min_npth_to_track_nm, FAB_SEV_REQUIRED},
      {"min_plated_slot_width", &d->min_plated_slot_width_nm, FAB_SEV_REQUIRED},
      {"min_unplated_slot_width", &d->min_unplated_slot_width_nm,
       FAB_SEV_REQUIRED},
      {"min_mask_opening_to_trace", &d->min_mask_opening_to_trace_nm,
       FAB_SEV_REQUIRED},
      {"min_npth_pad_ring", &d->recommended_npth_pad_ring_nm,
       FAB_SEV_RECOMMENDED},
      {"min_copper_to_edge", &d->min_copper_to_edge_nm, FAB_SEV_REQUIRED},
      {"min_mask_bridge", &d->min_soldermask_bridge_nm, FAB_SEV_REQUIRED},
      {"min_silk_line_width", &d->min_silkscreen_line_nm, FAB_SEV_REQUIRED},
      {"min_silk_text_height", &d->min_silkscreen_text_height_nm,
       FAB_SEV_REQUIRED},
      {"min_silk_to_pad", &d->min_silkscreen_to_pad_nm, FAB_SEV_REQUIRED},
      {"min_board_dimension", &d->min_board_dimension_nm, FAB_SEV_REQUIRED},
      {"min_board_thickness", &d->min_board_thickness_nm, FAB_SEV_REQUIRED},
      {"max_board_thickness", &d->max_board_thickness_nm, FAB_SEV_REQUIRED}};
  for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
    const FabRule *rule = select_single_rule(rules, d, map[i].kind);
    if (!rule || rule->severity != map[i].severity) {
      intent_error(error, COPPER_INTENT_ERR_SCHEMA, i, map[i].kind,
                   "fabrication ruleset must provide exactly one applicable "
                   "required rule");
      return COPPER_INTENT_ERR_SCHEMA;
    }
    if (map[i].severity == FAB_SEV_RECOMMENDED) {
      if (*map[i].field < rule->value)
        *map[i].field = rule->value;
    } else if (strcmp(map[i].kind, "max_board_thickness") == 0) {
      if (*map[i].field == 0 || *map[i].field > rule->value)
        *map[i].field = rule->value;
    } else if (*map[i].field < rule->value) {
      *map[i].field = rule->value;
    }
    if (*map[i].field < 0) {
      intent_error(error, COPPER_INTENT_ERR_RANGE, i, map[i].kind,
                   "fabrication rule value is invalid");
      return COPPER_INTENT_ERR_RANGE;
    }
    if (i == 0u) {
      d->source_url = rule->source_url;
      d->retrieved = rule->retrieved;
    } else if ((d->source_url &&
                strcmp(d->source_url, rule->source_url) != 0) ||
               (d->retrieved && strcmp(d->retrieved, rule->retrieved) != 0)) {
      intent_error(error, COPPER_INTENT_ERR_SCHEMA, i, map[i].kind,
                   "applicable DFM rules have mixed provenance; split the rule "
                   "profile before applying");
      return COPPER_INTENT_ERR_SCHEMA;
    }
  }
  if (d->board_thickness_nm < d->min_board_thickness_nm ||
      d->board_thickness_nm > d->max_board_thickness_nm) {
    intent_error(error, COPPER_INTENT_ERR_RANGE, SIZE_MAX, "board_thickness_mm",
                 "nominal board thickness is outside the selected fabrication "
                 "profile range");
    return COPPER_INTENT_ERR_RANGE;
  }
  if (d->preferred_track_width_nm < d->min_track_width_nm ||
      d->preferred_clearance_nm < d->min_clearance_nm ||
      d->preferred_via_diameter_nm < d->min_via_diameter_nm ||
      d->preferred_via_drill_nm < d->min_via_drill_nm ||
      d->preferred_via_diameter_nm <= d->preferred_via_drill_nm ||
      (d->preferred_via_diameter_nm - d->preferred_via_drill_nm) / 2 <
          d->min_via_annular_ring_nm) {
    intent_error(
        error, COPPER_INTENT_ERR_RANGE, SIZE_MAX, "dfm.preferred_*",
        "routing preferences violate one or more selected fabrication limits");
    return COPPER_INTENT_ERR_RANGE;
  }
  if (d->min_board_dimension_nm <= 0 || d->min_track_width_nm <= 0 ||
      d->min_clearance_nm <= 0 || d->min_drill_nm <= 0 ||
      d->min_via_diameter_nm <= 0 || d->min_via_drill_nm <= 0 ||
      d->min_pth_annular_ring_nm <= 0 || d->min_npth_drill_nm <= 0 ||
      d->min_hole_to_hole_via_nm <= 0 || d->min_hole_to_hole_pad_nm <= 0 ||
      d->min_smd_pad_size_nm <= 0 || d->min_pad_to_pad_diffnet_nm <= 0 ||
      d->min_pad_to_track_nm <= 0 || d->min_viahole_to_track_nm <= 0 ||
      d->min_pth_to_track_nm <= 0 || d->min_npth_to_track_nm <= 0 ||
      d->min_plated_slot_width_nm <= 0 || d->min_unplated_slot_width_nm <= 0 ||
      d->min_mask_opening_to_trace_nm <= 0 || d->min_copper_to_edge_nm <= 0 ||
      d->min_soldermask_bridge_nm <= 0 || d->min_silkscreen_line_nm <= 0 ||
      d->min_silkscreen_text_height_nm <= 0) {
    intent_error(
        error, COPPER_INTENT_ERR_SCHEMA, SIZE_MAX, "dfm.rules",
        "selected DFM profile is missing one or more required rule values");
    return COPPER_INTENT_ERR_SCHEMA;
  }
  d->fabrication_rules_applied = true;
  d->profile_capabilities_applicable = true;
  d->defaulted_fields &= ~COPPER_DFM_DEFAULT_RULES;
  if (!intent->dfm_was_supplied)
    d->source = COPPER_INTENT_DFM_DEFAULT_PROFILE;
  else
    d->source = d->defaulted_fields == 0u ? COPPER_INTENT_DFM_EXPLICIT
                                          : COPPER_INTENT_DFM_MERGED_DEFAULTS;
  intent->dfm = candidate;
  return COPPER_INTENT_OK;
}

const char *copper_design_intent_status_name(CopperDesignIntentStatus s) {
  switch (s) {
  case COPPER_INTENT_OK:
    return "OK";
  case COPPER_INTENT_ERR_ARGUMENT:
    return "ARGUMENT";
  case COPPER_INTENT_ERR_JSON:
    return "JSON";
  case COPPER_INTENT_ERR_SCHEMA:
    return "SCHEMA";
  case COPPER_INTENT_ERR_VERSION:
    return "VERSION";
  case COPPER_INTENT_ERR_TYPE:
    return "TYPE";
  case COPPER_INTENT_ERR_RANGE:
    return "RANGE";
  case COPPER_INTENT_ERR_DUPLICATE:
    return "DUPLICATE";
  case COPPER_INTENT_ERR_MEMORY:
    return "MEMORY";
  case COPPER_INTENT_ERR_CONFLICT:
    return "CONFLICT";
  default:
    return "UNKNOWN";
  }
}

CopperDesignIntentStatus
copper_design_intent_parse(Arena *arena, const char *json, size_t json_length,
                           CopperDesignIntent *out,
                           CopperDesignIntentError *error) {
  /* Keep status propagation correct even when the caller does not request
   * diagnostic details. The parser uses the error status internally when
   * helper routines report a failure. */
  CopperDesignIntentError local_error;
  if (!error)
    error = &local_error;
  memset(error, 0, sizeof(*error));
  if (!arena || !json || !out) {
    intent_error(error, COPPER_INTENT_ERR_ARGUMENT, SIZE_MAX, NULL,
                 "arena, JSON source and output are required");
    return COPPER_INTENT_ERR_ARGUMENT;
  }
  memset(out, 0, sizeof(*out));
  CopperJsonDocument doc;
  CopperJsonStatus js = copper_json_parse(arena, json, json_length, &doc,
                                          error ? &error->json_error : NULL);
  if (js != COPPER_JSON_OK) {
    intent_error(error,
                 js == COPPER_JSON_ERR_MEMORY ? COPPER_INTENT_ERR_MEMORY
                                              : COPPER_INTENT_ERR_JSON,
                 SIZE_MAX, NULL, copper_json_status_name(js));
    return error ? error->status : COPPER_INTENT_ERR_JSON;
  }
  if (!token_is(&doc, doc.root, COPPER_JSON_OBJECT)) {
    intent_error(error, COPPER_INTENT_ERR_SCHEMA, SIZE_MAX, "$",
                 "design intent root must be an object");
    return COPPER_INTENT_ERR_SCHEMA;
  }
  static const char *const root_keys[] = {
      "schema",      "schema_version", "design_id", "name",
      "description", "components",     "nets",      "connections",
      "no_connects", "requirements",   "dfm"};
  if (!object_has_only_fields(&doc, doc.root, root_keys,
                              sizeof(root_keys) / sizeof(root_keys[0]), "$",
                              SIZE_MAX, error))
    return COPPER_INTENT_ERR_SCHEMA;
  const char *schema = NULL;
  if (!copy_string(arena, &doc, doc.root, "schema", &schema, true, error,
                   SIZE_MAX))
    return error ? error->status : COPPER_INTENT_ERR_SCHEMA;
  if (strcmp(schema, COPPER_DESIGN_INTENT_SCHEMA) != 0) {
    intent_error(error, COPPER_INTENT_ERR_SCHEMA, SIZE_MAX, "schema",
                 "schema identifier is not copper.design-intent");
    return COPPER_INTENT_ERR_SCHEMA;
  }
  int64_t version = 0;
  size_t ver = copper_json_object_get(&doc, doc.root, "schema_version");
  if (ver == TOK_NONE || !copper_json_token_i64(&doc, ver, &version)) {
    intent_error(error, COPPER_INTENT_ERR_SCHEMA, SIZE_MAX, "schema_version",
                 "schema_version must be an integer");
    return COPPER_INTENT_ERR_SCHEMA;
  }
  if (version != COPPER_DESIGN_INTENT_VERSION) {
    intent_error(error, COPPER_INTENT_ERR_VERSION, SIZE_MAX, "schema_version",
                 "unsupported design-intent schema version");
    return COPPER_INTENT_ERR_VERSION;
  }
  out->schema_version = (uint32_t)version;
  if (!copy_optional(&doc, doc.root, "design_id", arena, &out->design_id, error,
                     SIZE_MAX) ||
      !copy_optional(&doc, doc.root, "name", arena, &out->name, error,
                     SIZE_MAX) ||
      !copy_optional(&doc, doc.root, "description", arena, &out->description,
                     error, SIZE_MAX))
    return error ? error->status : COPPER_INTENT_ERR_TYPE;

  size_t components = copper_json_object_get(&doc, doc.root, "components");
  if (components == TOK_NONE ||
      !token_is(&doc, components, COPPER_JSON_ARRAY)) {
    intent_error(error, COPPER_INTENT_ERR_SCHEMA, SIZE_MAX, "components",
                 "components must be a required array");
    return COPPER_INTENT_ERR_SCHEMA;
  }
  out->component_count = doc.tokens[components].child_count;
  if (out->component_count == 0u) {
    intent_error(error, COPPER_INTENT_ERR_SCHEMA, SIZE_MAX, "components",
                 "components array must contain at least one component");
    return COPPER_INTENT_ERR_SCHEMA;
  }
  out->components =
      out->component_count
          ? (CopperIntentComponent *)arena_alloc_array(
                arena, sizeof(*out->components), out->component_count)
          : NULL;
  if (out->component_count && !out->components) {
    intent_error(error, COPPER_INTENT_ERR_MEMORY, SIZE_MAX, "components",
                 "unable to allocate component records");
    return COPPER_INTENT_ERR_MEMORY;
  }
  for (size_t i = 0; i < out->component_count; ++i) {
    size_t item = copper_json_array_at(&doc, components, i);
    if (!parse_component(arena, &doc, item, i, &out->components[i], error))
      return error ? error->status : COPPER_INTENT_ERR_SCHEMA;
    for (size_t j = 0; j < i; ++j)
      if (strcmp(out->components[i].reference, out->components[j].reference) ==
          0) {
        intent_error(error, COPPER_INTENT_ERR_DUPLICATE, i, "reference",
                     "component reference is duplicated");
        return COPPER_INTENT_ERR_DUPLICATE;
      }
  }
  size_t nets = copper_json_object_get(&doc, doc.root, "nets");
  if (nets != TOK_NONE) {
    if (!token_is(&doc, nets, COPPER_JSON_ARRAY)) {
      intent_error(error, COPPER_INTENT_ERR_TYPE, SIZE_MAX, "nets",
                   "nets must be an array");
      return COPPER_INTENT_ERR_TYPE;
    }
    out->net_count = doc.tokens[nets].child_count;
    out->nets = out->net_count ? (CopperIntentNet *)arena_alloc_array(
                                     arena, sizeof(*out->nets), out->net_count)
                               : NULL;
    if (out->net_count && !out->nets)
      return COPPER_INTENT_ERR_MEMORY;
    for (size_t i = 0; i < out->net_count; ++i) {
      if (!parse_net(arena, &doc, copper_json_array_at(&doc, nets, i), i,
                     &out->nets[i], error))
        return error ? error->status : COPPER_INTENT_ERR_SCHEMA;
      for (size_t j = 0; j < i; ++j)
        if (!strcmp(out->nets[i].name, out->nets[j].name)) {
          intent_error(error, COPPER_INTENT_ERR_DUPLICATE, i, "net.name",
                       "net name is duplicated");
          return COPPER_INTENT_ERR_DUPLICATE;
        }
    }
  }

  size_t conns = copper_json_object_get(&doc, doc.root, "connections");
  if (conns != TOK_NONE) {
    if (!token_is(&doc, conns, COPPER_JSON_ARRAY)) {
      intent_error(error, COPPER_INTENT_ERR_TYPE, SIZE_MAX, "connections",
                   "connections must be an array");
      return COPPER_INTENT_ERR_TYPE;
    }
    out->connection_count = doc.tokens[conns].child_count;
    out->connections =
        out->connection_count
            ? (CopperIntentConnection *)arena_alloc_array(
                  arena, sizeof(*out->connections), out->connection_count)
            : NULL;
    if (out->connection_count && !out->connections)
      return COPPER_INTENT_ERR_MEMORY;
    for (size_t i = 0; i < out->connection_count; ++i) {
      if (!parse_connection(arena, &doc, copper_json_array_at(&doc, conns, i),
                            i, &out->connections[i], error))
        return error ? error->status : COPPER_INTENT_ERR_SCHEMA;
      for (size_t j = 0; j < i; ++j) {
        if (strcmp(out->connections[i].reference,
                   out->connections[j].reference) == 0 &&
            strcmp(out->connections[i].pin, out->connections[j].pin) == 0) {
          intent_error(error, COPPER_INTENT_ERR_DUPLICATE, i, "connections.pin",
                       "a component pin may appear in only one connection");
          return COPPER_INTENT_ERR_DUPLICATE;
        }
      }
    }
  }

  if (!validate_net_sources(out, error)) {
    return error ? error->status : COPPER_INTENT_ERR_CONFLICT;
  }

  /* Explicit no-connect declarations are separate from ordinary nets.
   * A pin cannot be both connected and intentionally left unconnected. */
  size_t no_connects = copper_json_object_get(&doc, doc.root, "no_connects");
  if (no_connects != TOK_NONE) {
    if (!token_is(&doc, no_connects, COPPER_JSON_ARRAY)) {
      intent_error(error, COPPER_INTENT_ERR_TYPE, SIZE_MAX, "no_connects",
                   "no_connects must be an array");
      return COPPER_INTENT_ERR_TYPE;
    }
    out->no_connect_count = doc.tokens[no_connects].child_count;
    out->no_connects =
        out->no_connect_count
            ? (CopperIntentNoConnect *)arena_alloc_array(
                  arena, sizeof(*out->no_connects), out->no_connect_count)
            : NULL;
    if (out->no_connect_count && !out->no_connects) {
      intent_error(error, COPPER_INTENT_ERR_MEMORY, SIZE_MAX, "no_connects",
                   "unable to allocate no-connect declarations");
      return COPPER_INTENT_ERR_MEMORY;
    }
    for (size_t i = 0; i < out->no_connect_count; ++i) {
      if (!parse_no_connect(arena, &doc,
                            copper_json_array_at(&doc, no_connects, i), i,
                            &out->no_connects[i], error))
        return error ? error->status : COPPER_INTENT_ERR_SCHEMA;

      for (size_t j = 0; j < i; ++j) {
        if (strcmp(out->no_connects[i].reference,
                   out->no_connects[j].reference) == 0 &&
            strcmp(out->no_connects[i].pin, out->no_connects[j].pin) == 0) {
          intent_error(
              error, COPPER_INTENT_ERR_DUPLICATE, i, "no_connects.pin",
              "a component pin may appear in only one no-connect declaration");
          return COPPER_INTENT_ERR_DUPLICATE;
        }
      }
      for (size_t j = 0; j < out->connection_count; ++j) {
        if (strcmp(out->no_connects[i].reference,
                   out->connections[j].reference) == 0 &&
            strcmp(out->no_connects[i].pin, out->connections[j].pin) == 0) {
          intent_error(error, COPPER_INTENT_ERR_CONFLICT, i, "no_connects.pin",
                       "the pin is declared both connected to a net and "
                       "explicitly no-connect");
          return COPPER_INTENT_ERR_CONFLICT;
        }
      }
    }
  }

  size_t reqs = copper_json_object_get(&doc, doc.root, "requirements");
  if (reqs != TOK_NONE) {
    if (!token_is(&doc, reqs, COPPER_JSON_ARRAY)) {
      intent_error(error, COPPER_INTENT_ERR_TYPE, SIZE_MAX, "requirements",
                   "requirements must be an array");
      return COPPER_INTENT_ERR_TYPE;
    }
    out->requirement_count = doc.tokens[reqs].child_count;
    out->requirements =
        out->requirement_count
            ? (CopperIntentRequirement *)arena_alloc_array(
                  arena, sizeof(*out->requirements), out->requirement_count)
            : NULL;
    if (out->requirement_count && !out->requirements)
      return COPPER_INTENT_ERR_MEMORY;
    for (size_t i = 0; i < out->requirement_count; ++i)
      if (!parse_requirement(arena, &doc, copper_json_array_at(&doc, reqs, i),
                             i, &out->requirements[i], error))
        return error ? error->status : COPPER_INTENT_ERR_SCHEMA;
  }

  if (!apply_dfm(arena, &doc, copper_json_object_get(&doc, doc.root, "dfm"),
                 out, error))
    return error ? error->status : COPPER_INTENT_ERR_SCHEMA;
  out->complete = out->component_count > 0u;
  return COPPER_INTENT_OK;
}
