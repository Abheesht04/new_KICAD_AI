#include "copper_r3.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

#define R3_NONE COPPER_JSON_NO_TOKEN

static void r3_error(CopperR3Error *error, CopperR3Status status,
                     size_t item_index, const char *field,
                     const char *message) {
  if (error == NULL)
    return;
  error->status = status;
  error->item_index = item_index;
  error->field = field;
  error->message = message;
}

static bool token_is(const CopperJsonDocument *doc, size_t token,
                     CopperJsonType type) {
  return doc != NULL && token != R3_NONE && token < doc->token_count &&
         doc->tokens[token].type == type;
}

static bool copy_string(Arena *arena, const CopperJsonDocument *doc,
                        size_t object, const char *key, const char **out,
                        bool required, CopperR3Error *error,
                        size_t item_index) {
  size_t token = copper_json_object_get(doc, object, key);
  if (token == R3_NONE) {
    *out = NULL;
    if (required)
      r3_error(error, COPPER_R3_ERR_SCHEMA, item_index, key,
               "required string field is missing");
    return !required;
  }
  if (!token_is(doc, token, COPPER_JSON_STRING)) {
    r3_error(error, COPPER_R3_ERR_TYPE, item_index, key,
             "field must be a JSON string");
    return false;
  }
  if (!copper_json_token_string(doc, token, arena, out)) {
    r3_error(error, COPPER_R3_ERR_MEMORY, item_index, key,
             "could not copy decoded string");
    return false;
  }
  if (required && (*out == NULL || (*out)[0] == '\0')) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, item_index, key,
             "required string field must not be empty");
    return false;
  }
  return true;
}

static bool copy_bool(const CopperJsonDocument *doc, size_t object,
                      const char *key, bool *out, bool default_value,
                      CopperR3Error *error, size_t item_index) {
  size_t token = copper_json_object_get(doc, object, key);
  *out = default_value;
  if (token == R3_NONE)
    return true;
  if (!copper_json_token_bool(doc, token, out)) {
    r3_error(error, COPPER_R3_ERR_TYPE, item_index, key,
             "field must be a JSON boolean");
    return false;
  }
  return true;
}

static bool object_has_only_fields(const CopperJsonDocument *doc,
                                   size_t object,
                                   const char *const *keys, size_t key_count,
                                   CopperR3Error *error, size_t item_index,
                                   const char *field) {
  if (copper_json_object_keys_allowed(doc, object, keys, key_count))
    return true;
  r3_error(error, COPPER_R3_ERR_SCHEMA, item_index, field,
           "object contains a field not defined by this R3 schema version");
  return false;
}

static bool parse_decimal_scaled(const char *text, int64_t scale,
                                 int64_t *out) {
  const char *p = text;
  bool negative = false;
  uint64_t whole = 0u;
  uint64_t fraction = 0u;
  uint64_t fraction_scale = 1u;
  uint64_t multiplier;
  uint64_t result;
  size_t fraction_digits = 0u;
  if (text == NULL || out == NULL || scale <= 0)
    return false;
  while (isspace((unsigned char)*p))
    ++p;
  if (*p == '+' || *p == '-') {
    negative = *p == '-';
    ++p;
  }
  if (!isdigit((unsigned char)*p) && *p != '.')
    return false;
  while (isdigit((unsigned char)*p)) {
    unsigned digit = (unsigned)(*p - '0');
    if (whole > (UINT64_MAX - digit) / 10u)
      return false;
    whole = whole * 10u + digit;
    ++p;
  }
  if (*p == '.') {
    ++p;
    while (isdigit((unsigned char)*p)) {
      unsigned digit = (unsigned)(*p - '0');
      if (fraction_digits >= 18u ||
          fraction > (UINT64_MAX - digit) / 10u ||
          fraction_scale > UINT64_MAX / 10u)
        return false;
      fraction = fraction * 10u + digit;
      fraction_scale *= 10u;
      ++fraction_digits;
      ++p;
    }
    if (fraction_digits == 0u)
      return false;
  }
  while (isspace((unsigned char)*p))
    ++p;
  if (*p != '\0')
    return false;
  multiplier = (uint64_t)scale;
  if (whole > UINT64_MAX / multiplier)
    return false;
  result = whole * multiplier;
  if (fraction_digits != 0u) {
    uint64_t product;
    if (fraction > UINT64_MAX / multiplier)
      return false;
    product = fraction * multiplier;
    if (product % fraction_scale != 0u)
      return false;
    product /= fraction_scale;
    if (result > UINT64_MAX - product)
      return false;
    result += product;
  }
  if (negative) {
    if (result > (uint64_t)INT64_MAX + 1u)
      return false;
    *out = result == (uint64_t)INT64_MAX + 1u ? INT64_MIN
                                                : -(int64_t)result;
  } else {
    if (result > (uint64_t)INT64_MAX)
      return false;
    *out = (int64_t)result;
  }
  return true;
}

static bool copy_scaled_number(const CopperJsonDocument *doc, size_t object,
                               const char *key, int64_t scale, bool *has,
                               int64_t *value, CopperR3Error *error,
                               size_t item_index) {
  size_t token = copper_json_object_get(doc, object, key);
  *has = token != R3_NONE;
  if (!*has)
    return true;
  if (!copper_json_token_scaled_i64(doc, token, scale, value)) {
    r3_error(error, COPPER_R3_ERR_RANGE, item_index, key,
             "decimal is not exactly representable in canonical units");
    return false;
  }
  return true;
}

static bool copy_optional_number(const CopperJsonDocument *doc,
                                 size_t object, const char *key, bool *has,
                                 double *value, CopperR3Error *error,
                                 size_t item_index) {
  size_t token = copper_json_object_get(doc, object, key);
  int64_t canonical = 0;
  int64_t scale = strcmp(key, "frequency_hz") == 0
                      ? INT64_C(1000000)  /* microhertz */
                      : INT64_C(1000000000000); /* picoseconds */
  *has = token != R3_NONE;
  if (!*has)
    return true;
  if (!token_is(doc, token, COPPER_JSON_NUMBER)) {
    r3_error(error, COPPER_R3_ERR_TYPE, item_index, key,
             "field must be a JSON number");
    return false;
  }
  if (!copper_json_token_scaled_i64(doc, token, scale, &canonical) ||
      canonical <= 0) {
    r3_error(error, COPPER_R3_ERR_RANGE, item_index, key,
             "value must be positive and exactly representable in the deterministic analysis unit");
    return false;
  }
  *value = (double)canonical / (double)scale;
  if (!isfinite(*value) || *value <= 0.0) {
    r3_error(error, COPPER_R3_ERR_RANGE, item_index, key,
             "numeric field is outside the supported analysis range");
    return false;
  }
  return true;
}

static CopperR3Quantity parse_quantity(const char *text) {
  if (text == NULL) return COPPER_R3_Q_INVALID;
  if (strcmp(text, "voltage") == 0) return COPPER_R3_Q_VOLTAGE;
  if (strcmp(text, "current") == 0) return COPPER_R3_Q_CURRENT;
  if (strcmp(text, "power") == 0) return COPPER_R3_Q_POWER;
  if (strcmp(text, "resistance") == 0) return COPPER_R3_Q_RESISTANCE;
  if (strcmp(text, "temperature") == 0) return COPPER_R3_Q_TEMPERATURE;
  if (strcmp(text, "length") == 0) return COPPER_R3_Q_LENGTH;
  if (strcmp(text, "layers") == 0) return COPPER_R3_Q_LAYERS;
  if (strcmp(text, "cost") == 0) return COPPER_R3_Q_COST;
  return COPPER_R3_Q_INVALID;
}

static CopperR3Check parse_check(const char *text) {
  if (text == NULL) return COPPER_R3_CHECK_INVALID;
  if (strcmp(text, "mna_dc") == 0) return COPPER_R3_CHECK_MNA_DC;
  if (strcmp(text, "mna_ac") == 0) return COPPER_R3_CHECK_MNA_AC;
  if (strcmp(text, "mna_tran") == 0) return COPPER_R3_CHECK_MNA_TRAN;
  if (strcmp(text, "geometry") == 0) return COPPER_R3_CHECK_GEOMETRY;
  if (strcmp(text, "dfm") == 0) return COPPER_R3_CHECK_DFM;
  if (strcmp(text, "bom") == 0) return COPPER_R3_CHECK_BOM;
  if (strcmp(text, "catalogue") == 0) return COPPER_R3_CHECK_CATALOGUE;
  return COPPER_R3_CHECK_INVALID;
}

static bool unit_scale(CopperR3Quantity quantity, const char *unit,
                       int64_t *scale, const char **base_unit) {
  *scale = 0;
  *base_unit = NULL;
#define UNIT(name, multiplier, canonical)                                      \
  if (strcmp(unit, name) == 0) {                                               \
    *scale = multiplier;                                                      \
    *base_unit = canonical;                                                    \
    return true;                                                               \
  }
  switch (quantity) {
  case COPPER_R3_Q_VOLTAGE:
    UNIT("V", INT64_C(1000000), "uV")
    UNIT("mV", INT64_C(1000), "uV")
    UNIT("uV", INT64_C(1), "uV")
    break;
  case COPPER_R3_Q_CURRENT:
    UNIT("A", INT64_C(1000000), "uA")
    UNIT("mA", INT64_C(1000), "uA")
    UNIT("uA", INT64_C(1), "uA")
    break;
  case COPPER_R3_Q_POWER:
    UNIT("W", INT64_C(1000000), "uW")
    UNIT("mW", INT64_C(1000), "uW")
    UNIT("uW", INT64_C(1), "uW")
    break;
  case COPPER_R3_Q_RESISTANCE:
    UNIT("ohm", INT64_C(1000000), "uohm")
    UNIT("kohm", INT64_C(1000000000), "uohm")
    UNIT("mohm", INT64_C(1000), "uohm")
    UNIT("uohm", INT64_C(1), "uohm")
    break;
  case COPPER_R3_Q_TEMPERATURE:
    UNIT("C", INT64_C(1000), "mC")
    UNIT("mC", INT64_C(1), "mC")
    break;
  case COPPER_R3_Q_LENGTH:
    UNIT("mm", INT64_C(1000000), "nm")
    UNIT("um", INT64_C(1000), "nm")
    UNIT("nm", INT64_C(1), "nm")
    break;
  case COPPER_R3_Q_LAYERS:
    UNIT("count", INT64_C(1), "count")
    break;
  case COPPER_R3_Q_COST:
    UNIT("INR", INT64_C(1000000), "micro-INR")
    UNIT("USD", INT64_C(1000000), "micro-USD")
    break;
  default:
    break;
  }
#undef UNIT
  return false;
}

static bool quantity_check_compatible(CopperR3Quantity quantity,
                                      CopperR3Check check) {
  if (check == COPPER_R3_CHECK_CATALOGUE)
    return quantity == COPPER_R3_Q_VOLTAGE ||
           quantity == COPPER_R3_Q_CURRENT ||
           quantity == COPPER_R3_Q_POWER ||
           quantity == COPPER_R3_Q_RESISTANCE ||
           quantity == COPPER_R3_Q_TEMPERATURE ||
           quantity == COPPER_R3_Q_LENGTH;
  if (check == COPPER_R3_CHECK_MNA_DC)
    return quantity == COPPER_R3_Q_VOLTAGE ||
           quantity == COPPER_R3_Q_CURRENT ||
           quantity == COPPER_R3_Q_POWER ||
           quantity == COPPER_R3_Q_RESISTANCE;
  if (check == COPPER_R3_CHECK_MNA_AC || check == COPPER_R3_CHECK_MNA_TRAN)
    return quantity == COPPER_R3_Q_VOLTAGE;
  if (check == COPPER_R3_CHECK_GEOMETRY)
    return quantity == COPPER_R3_Q_LENGTH || quantity == COPPER_R3_Q_LAYERS;
  if (check == COPPER_R3_CHECK_DFM)
    return quantity == COPPER_R3_Q_LENGTH || quantity == COPPER_R3_Q_LAYERS ||
           quantity == COPPER_R3_Q_TEMPERATURE;
  if (check == COPPER_R3_CHECK_BOM)
    return quantity == COPPER_R3_Q_COST;
  return false;
}

static bool parse_requirement(Arena *arena, const CopperJsonDocument *doc,
                              size_t object, size_t index,
                              CopperR3Requirement *requirement,
                              CopperR3Error *error) {
  static const char *const keys[] = {
      "id", "quantity", "subject_kind", "subject", "condition", "check",
      "unit", "minimum", "maximum", "frequency_hz", "time_step_s",
      "stop_time_s", "source_text", "source_language"};
  int64_t scale = 0;
  memset(requirement, 0, sizeof(*requirement));
  if (!token_is(doc, object, COPPER_JSON_OBJECT)) {
    r3_error(error, COPPER_R3_ERR_TYPE, index, "requirements",
             "each requirement must be an object");
    return false;
  }
  if (!object_has_only_fields(doc, object, keys,
                              sizeof(keys) / sizeof(keys[0]), error, index,
                              "requirements"))
    return false;
  if (!copy_string(arena, doc, object, "id", &requirement->id, true, error,
                   index) ||
      !copy_string(arena, doc, object, "quantity",
                   &requirement->quantity_text, true, error, index) ||
      !copy_string(arena, doc, object, "subject_kind",
                   &requirement->subject_kind, true, error, index) ||
      !copy_string(arena, doc, object, "subject", &requirement->subject, true,
                   error, index) ||
      !copy_string(arena, doc, object, "condition", &requirement->condition,
                   false, error, index) ||
      !copy_string(arena, doc, object, "check", &requirement->check_text,
                   true, error, index) ||
      !copy_string(arena, doc, object, "unit", &requirement->unit, true,
                   error, index) ||
      !copy_string(arena, doc, object, "source_text",
                   &requirement->source_text, false, error, index) ||
      !copy_string(arena, doc, object, "source_language",
                   &requirement->source_language, false, error, index))
    return false;
  if (requirement->source_language != NULL &&
      strcmp(requirement->source_language, "en") != 0) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "source_language",
             "Copper R3 currently accepts English-only source evidence");
    return false;
  }
  requirement->quantity = parse_quantity(requirement->quantity_text);
  requirement->check = parse_check(requirement->check_text);
  if (requirement->quantity == COPPER_R3_Q_INVALID ||
      requirement->check == COPPER_R3_CHECK_INVALID) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "quantity/check",
             "unsupported quantity or check family");
    return false;
  }
  if (strcmp(requirement->subject_kind, "net") != 0 &&
      strcmp(requirement->subject_kind, "component") != 0 &&
      strcmp(requirement->subject_kind, "board") != 0 &&
      strcmp(requirement->subject_kind, "design") != 0) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "subject_kind",
             "unsupported subject kind");
    return false;
  }
  if (!quantity_check_compatible(requirement->quantity, requirement->check)) {
    r3_error(error, COPPER_R3_ERR_CONFLICT, index, "check",
             "check family is incompatible with the requested quantity");
    return false;
  }
  if (!unit_scale(requirement->quantity, requirement->unit, &scale,
                   &requirement->canonical_unit)) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "unit",
             "unit is not valid for the selected quantity");
    return false;
  }
  if (!copy_scaled_number(doc, object, "minimum", scale,
                          &requirement->has_minimum, &requirement->minimum,
                          error, index) ||
      !copy_scaled_number(doc, object, "maximum", scale,
                          &requirement->has_maximum, &requirement->maximum,
                          error, index) ||
      !copy_optional_number(doc, object, "frequency_hz",
                            &requirement->has_frequency_hz,
                            &requirement->frequency_hz, error, index) ||
      !copy_optional_number(doc, object, "time_step_s",
                            &requirement->has_time_step_s,
                            &requirement->time_step_s, error, index) ||
      !copy_optional_number(doc, object, "stop_time_s",
                            &requirement->has_stop_time_s,
                            &requirement->stop_time_s, error, index))
    return false;
  if (!requirement->has_minimum && !requirement->has_maximum) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "minimum/maximum",
             "at least one numeric bound is required");
    return false;
  }
  if (requirement->has_minimum && requirement->has_maximum &&
      requirement->minimum > requirement->maximum) {
    r3_error(error, COPPER_R3_ERR_RANGE, index, "minimum/maximum",
             "minimum exceeds maximum");
    return false;
  }
  if ((requirement->quantity == COPPER_R3_Q_LENGTH ||
       requirement->quantity == COPPER_R3_Q_LAYERS ||
       requirement->quantity == COPPER_R3_Q_COST) &&
      ((requirement->has_minimum && requirement->minimum < 0) ||
       (requirement->has_maximum && requirement->maximum < 0))) {
    r3_error(error, COPPER_R3_ERR_RANGE, index, "minimum/maximum",
             "this quantity cannot have a negative bound");
    return false;
  }
  if (requirement->check != COPPER_R3_CHECK_CATALOGUE &&
      requirement->condition != NULL) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "condition",
             "condition is only valid for catalogue rating requirements");
    return false;
  }
  if (requirement->check == COPPER_R3_CHECK_CATALOGUE &&
      (strcmp(requirement->subject_kind, "component") != 0 ||
       requirement->condition == NULL ||
       (strcmp(requirement->condition, "nominal") != 0 &&
        strcmp(requirement->condition, "minimum") != 0 &&
        strcmp(requirement->condition, "typical") != 0 &&
        strcmp(requirement->condition, "maximum") != 0))) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "condition",
             "catalogue checks require a component subject and condition of nominal, minimum, typical or maximum");
    return false;
  }
  if ((requirement->check == COPPER_R3_CHECK_MNA_AC &&
       !requirement->has_frequency_hz) ||
      (requirement->check == COPPER_R3_CHECK_MNA_TRAN &&
       (!requirement->has_time_step_s || !requirement->has_stop_time_s))) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "analysis_parameters",
             "AC checks require frequency_hz; transient checks require time_step_s and stop_time_s");
    return false;
  }
  if ((requirement->check == COPPER_R3_CHECK_MNA_DC) &&
      (requirement->has_frequency_hz || requirement->has_time_step_s ||
       requirement->has_stop_time_s)) {
    r3_error(error, COPPER_R3_ERR_CONFLICT, index, "analysis_parameters",
             "DC checks cannot specify AC or transient parameters");
    return false;
  }
  if ((requirement->check == COPPER_R3_CHECK_MNA_AC) &&
      (requirement->has_time_step_s || requirement->has_stop_time_s)) {
    r3_error(error, COPPER_R3_ERR_CONFLICT, index, "analysis_parameters",
             "AC checks may specify frequency_hz only");
    return false;
  }
  if ((requirement->check == COPPER_R3_CHECK_MNA_TRAN) &&
      requirement->has_frequency_hz) {
    r3_error(error, COPPER_R3_ERR_CONFLICT, index, "analysis_parameters",
             "transient checks may specify time_step_s and stop_time_s only");
    return false;
  }
  if (requirement->has_time_step_s && requirement->has_stop_time_s &&
      requirement->time_step_s > requirement->stop_time_s) {
    r3_error(error, COPPER_R3_ERR_RANGE, index, "time_step_s",
             "time_step_s cannot exceed stop_time_s");
    return false;
  }
  return true;
}

static bool parse_assumption(Arena *arena, const CopperJsonDocument *doc,
                             size_t object, size_t index,
                             CopperR3Assumption *assumption,
                             CopperR3Error *error) {
  static const char *const keys[] = {
      "id", "statement", "value", "unit", "rationale", "source_text",
      "source_language", "state", "required_to_proceed"};
  const char *state_text = NULL;
  memset(assumption, 0, sizeof(*assumption));
  if (!token_is(doc, object, COPPER_JSON_OBJECT)) {
    r3_error(error, COPPER_R3_ERR_TYPE, index, "assumptions",
             "each assumption must be an object");
    return false;
  }
  if (!object_has_only_fields(doc, object, keys,
                              sizeof(keys) / sizeof(keys[0]), error, index,
                              "assumptions"))
    return false;
  if (!copy_string(arena, doc, object, "id", &assumption->id, true, error,
                   index) ||
      !copy_string(arena, doc, object, "statement", &assumption->statement,
                   true, error, index) ||
      !copy_string(arena, doc, object, "value", &assumption->value, false,
                   error, index) ||
      !copy_string(arena, doc, object, "unit", &assumption->unit, false,
                   error, index) ||
      !copy_string(arena, doc, object, "rationale", &assumption->rationale,
                   false, error, index) ||
      !copy_string(arena, doc, object, "source_text", &assumption->source_text,
                   false, error, index) ||
      !copy_string(arena, doc, object, "source_language",
                   &assumption->source_language, false, error, index) ||
      !copy_string(arena, doc, object, "state", &state_text, false, error,
                   index) ||
      !copy_bool(doc, object, "required_to_proceed",
                 &assumption->required_to_proceed, false, error, index))
    return false;
  if (assumption->source_language != NULL &&
      strcmp(assumption->source_language, "en") != 0) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "source_language",
             "Copper R3 currently accepts English-only source evidence");
    return false;
  }
  if (state_text != NULL && strcmp(state_text, "proposed") != 0) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "state",
             "input JSON may only propose assumptions; confirmed/rejected states must come from trusted Design State events");
    return false;
  }
  assumption->state = COPPER_R3_ASSUMPTION_PROPOSED;
  return true;
}

static bool parse_constraint(Arena *arena, const CopperJsonDocument *doc,
                             size_t object, size_t index,
                             CopperR3Constraint *constraint,
                             CopperR3Error *error) {
  static const char *const keys[] = {
      "id", "kind", "subject", "value", "unit", "source_text", "mandatory"};
  static const char *const kinds[] = {
      "net_class", "track_width", "clearance", "keepout",
      "placement_group", "layer_count", "temperature_limit",
      "current_limit", "voltage_limit", "fabrication"};
  memset(constraint, 0, sizeof(*constraint));
  if (!token_is(doc, object, COPPER_JSON_OBJECT)) {
    r3_error(error, COPPER_R3_ERR_TYPE, index, "constraints",
             "each constraint must be an object");
    return false;
  }
  if (!object_has_only_fields(doc, object, keys,
                              sizeof(keys) / sizeof(keys[0]), error, index,
                              "constraints"))
    return false;
  if (!copy_string(arena, doc, object, "id", &constraint->id, true, error,
                   index) ||
      !copy_string(arena, doc, object, "kind", &constraint->kind, true, error,
                   index) ||
      !copy_string(arena, doc, object, "subject", &constraint->subject, false,
                   error, index) ||
      !copy_string(arena, doc, object, "value", &constraint->value, true,
                   error, index) ||
      !copy_string(arena, doc, object, "unit", &constraint->unit, false,
                   error, index) ||
      !copy_string(arena, doc, object, "source_text",
                   &constraint->source_text, false, error, index) ||
      !copy_bool(doc, object, "mandatory", &constraint->mandatory, true, error,
                 index))
    return false;
  bool kind_known = false;
  for (size_t i = 0u; i < sizeof(kinds) / sizeof(kinds[0]); ++i)
    if (strcmp(constraint->kind, kinds[i]) == 0) {
      kind_known = true;
      break;
    }
  if (!kind_known) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "kind",
             "unsupported constraint kind");
    return false;
  }
  if (strcmp(constraint->kind, "layer_count") == 0 ||
      strcmp(constraint->kind, "track_width") == 0 ||
      strcmp(constraint->kind, "clearance") == 0 ||
      strcmp(constraint->kind, "current_limit") == 0 ||
      strcmp(constraint->kind, "voltage_limit") == 0 ||
      strcmp(constraint->kind, "temperature_limit") == 0) {
    CopperR3Quantity quantity = COPPER_R3_Q_INVALID;
    if (strcmp(constraint->kind, "layer_count") == 0)
      quantity = COPPER_R3_Q_LAYERS;
    else if (strcmp(constraint->kind, "track_width") == 0 ||
             strcmp(constraint->kind, "clearance") == 0)
      quantity = COPPER_R3_Q_LENGTH;
    else if (strcmp(constraint->kind, "current_limit") == 0)
      quantity = COPPER_R3_Q_CURRENT;
    else if (strcmp(constraint->kind, "voltage_limit") == 0)
      quantity = COPPER_R3_Q_VOLTAGE;
    else
      quantity = COPPER_R3_Q_TEMPERATURE;
    int64_t scale = 0;
    if (constraint->unit == NULL ||
        !unit_scale(quantity, constraint->unit, &scale,
                    &constraint->canonical_unit) ||
        !parse_decimal_scaled(constraint->value, scale,
                              &constraint->canonical_value)) {
      r3_error(error, COPPER_R3_ERR_RANGE, index, "value/unit",
               "numeric constraint requires a supported unit and an exactly representable value");
      return false;
    }
    if (quantity != COPPER_R3_Q_TEMPERATURE &&
        constraint->canonical_value < 0) {
      r3_error(error, COPPER_R3_ERR_RANGE, index, "value",
               "this constraint cannot have a negative value");
      return false;
    }
    constraint->has_canonical_value = true;
  } else if (strcmp(constraint->kind, "net_class") == 0 &&
             (constraint->subject == NULL || constraint->subject[0] == '\0')) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, index, "subject",
             "net_class constraints require a net name as subject");
    return false;
  }
  return true;
}

static bool parse_clarification(Arena *arena, const CopperJsonDocument *doc,
                                size_t object, size_t index,
                                CopperR3Clarification *clarification,
                                CopperR3Error *error) {
  static const char *const keys[] = {
      "id", "question", "reason", "blocking_requirement_id", "blocking"};
  memset(clarification, 0, sizeof(*clarification));
  if (!token_is(doc, object, COPPER_JSON_OBJECT)) {
    r3_error(error, COPPER_R3_ERR_TYPE, index, "clarifications",
             "each clarification must be an object");
    return false;
  }
  if (!object_has_only_fields(doc, object, keys,
                              sizeof(keys) / sizeof(keys[0]), error, index,
                              "clarifications"))
    return false;
  if (!copy_string(arena, doc, object, "id", &clarification->id, true,
                   error, index) ||
      !copy_string(arena, doc, object, "question", &clarification->question,
                   true, error, index) ||
      !copy_string(arena, doc, object, "reason", &clarification->reason,
                   false, error, index) ||
      !copy_string(arena, doc, object, "blocking_requirement_id",
                   &clarification->blocking_requirement_id, false, error,
                   index) ||
      !copy_bool(doc, object, "blocking", &clarification->blocking, true,
                 error, index))
    return false;
  clarification->resolved = false;
  clarification->resolution = NULL;
  return true;
}

typedef bool (*R3ArrayParser)(Arena *, const CopperJsonDocument *, size_t,
                              size_t, void *, CopperR3Error *);

static bool parse_array(Arena *arena, const CopperJsonDocument *doc,
                        size_t root, const char *key, size_t *count,
                        void **items, size_t item_size, CopperR3Error *error,
                        R3ArrayParser parser) {
  size_t token = copper_json_object_get(doc, root, key);
  *count = 0u;
  *items = NULL;
  if (token == R3_NONE)
    return true;
  if (!token_is(doc, token, COPPER_JSON_ARRAY)) {
    r3_error(error, COPPER_R3_ERR_TYPE, SIZE_MAX, key,
             "field must be an array");
    return false;
  }
  *count = doc->tokens[token].child_count;
  if (*count == 0u)
    return true;
  *items = arena_alloc_array(arena, item_size, *count);
  if (*items == NULL) {
    r3_error(error, COPPER_R3_ERR_MEMORY, SIZE_MAX, key,
             "could not allocate array storage");
    return false;
  }
  memset(*items, 0, item_size * *count);
  for (size_t i = 0u; i < *count; ++i) {
    size_t child = copper_json_array_at(doc, token, i);
    if (!parser(arena, doc, child, i,
                (char *)*items + item_size * i, error))
      return false;
  }
  return true;
}

#define WRAP_PARSER(name, type, function)                                      \
  static bool name(Arena *arena, const CopperJsonDocument *doc, size_t object, \
                   size_t index, void *out, CopperR3Error *error) {            \
    return function(arena, doc, object, index, (type *)out, error);             \
  }
WRAP_PARSER(parse_requirement_wrapper, CopperR3Requirement, parse_requirement)
WRAP_PARSER(parse_assumption_wrapper, CopperR3Assumption, parse_assumption)
WRAP_PARSER(parse_constraint_wrapper, CopperR3Constraint, parse_constraint)
WRAP_PARSER(parse_clarification_wrapper, CopperR3Clarification,
            parse_clarification)
#undef WRAP_PARSER

static bool unique_ids(const char *const *ids, size_t count,
                       CopperR3Error *error, const char *field) {
  for (size_t i = 0u; i < count; ++i)
    for (size_t j = 0u; j < i; ++j)
      if (ids[i] != NULL && ids[j] != NULL && strcmp(ids[i], ids[j]) == 0) {
        r3_error(error, COPPER_R3_ERR_DUPLICATE, i, field,
                 "identifier is duplicated within its collection");
        return false;
      }
  return true;
}

CopperR3Status copper_r3_parse(Arena *arena, const char *json,
                               size_t json_length, CopperR3Intent *out,
                               CopperR3Error *error) {
  static const char *const root_keys[] = {
      "schema", "schema_version", "source_language", "original_request",
      "extraction_complete", "user_requested_autonomous_completion",
      "requirements", "assumptions", "constraints", "clarifications",
      "design"};
  CopperJsonDocument doc;
  int64_t version = 0;
  size_t version_token;
  if (error != NULL)
    memset(error, 0, sizeof(*error));
  if (arena == NULL || json == NULL || out == NULL) {
    r3_error(error, COPPER_R3_ERR_ARGUMENT, SIZE_MAX, "argument",
             "arena, JSON source and output are required");
    return COPPER_R3_ERR_ARGUMENT;
  }
  memset(out, 0, sizeof(*out));
  CopperJsonStatus json_status =
      copper_json_parse(arena, json, json_length, &doc,
                        error != NULL ? &error->json_error : NULL);
  if (json_status != COPPER_JSON_OK) {
    r3_error(error, json_status == COPPER_JSON_ERR_MEMORY
                        ? COPPER_R3_ERR_MEMORY
                        : COPPER_R3_ERR_JSON,
             SIZE_MAX, "json", copper_json_status_name(json_status));
    return error != NULL ? error->status : COPPER_R3_ERR_JSON;
  }
  if (!token_is(&doc, doc.root, COPPER_JSON_OBJECT) ||
      !object_has_only_fields(&doc, doc.root, root_keys,
                              sizeof(root_keys) / sizeof(root_keys[0]), error,
                              SIZE_MAX, "root"))
    return error != NULL ? error->status : COPPER_R3_ERR_SCHEMA;
  const char *schema = NULL;
  if (!copy_string(arena, &doc, doc.root, "schema", &schema, true, error,
                   SIZE_MAX))
    return error != NULL ? error->status : COPPER_R3_ERR_SCHEMA;
  if (strcmp(schema, COPPER_R3_SCHEMA) != 0) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, SIZE_MAX, "schema",
             "unexpected R3 schema identifier");
    return COPPER_R3_ERR_SCHEMA;
  }
  version_token = copper_json_object_get(&doc, doc.root, "schema_version");
  if (version_token == R3_NONE ||
      !copper_json_token_i64(&doc, version_token, &version)) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, SIZE_MAX, "schema_version",
             "schema_version must be an integer");
    return COPPER_R3_ERR_SCHEMA;
  }
  if (version != COPPER_R3_SCHEMA_VERSION) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, SIZE_MAX, "schema_version",
             "unsupported R3 schema version");
    return COPPER_R3_ERR_SCHEMA;
  }
  out->schema_version = (uint32_t)version;
  if (!copy_string(arena, &doc, doc.root, "source_language",
                   &out->source_language, false, error, SIZE_MAX) ||
      !copy_string(arena, &doc, doc.root, "original_request",
                   &out->original_request, true, error, SIZE_MAX) ||
      !copy_bool(&doc, doc.root, "extraction_complete",
                 &out->extraction_complete, false, error, SIZE_MAX) ||
      !copy_bool(&doc, doc.root, "user_requested_autonomous_completion",
                 &out->user_requested_autonomous_completion, false, error,
                 SIZE_MAX))
    return error != NULL ? error->status : COPPER_R3_ERR_SCHEMA;
  if (out->source_language != NULL && strcmp(out->source_language, "en") != 0) {
    r3_error(error, COPPER_R3_ERR_SCHEMA, SIZE_MAX, "source_language",
             "Copper R3 currently accepts English-only requests");
    return COPPER_R3_ERR_SCHEMA;
  }
  if (!parse_array(arena, &doc, doc.root, "requirements",
                   &out->requirement_count, (void **)&out->requirements,
                   sizeof(*out->requirements), error,
                   parse_requirement_wrapper) ||
      !parse_array(arena, &doc, doc.root, "assumptions",
                   &out->assumption_count, (void **)&out->assumptions,
                   sizeof(*out->assumptions), error,
                   parse_assumption_wrapper) ||
      !parse_array(arena, &doc, doc.root, "constraints",
                   &out->constraint_count, (void **)&out->constraints,
                   sizeof(*out->constraints), error,
                   parse_constraint_wrapper) ||
      !parse_array(arena, &doc, doc.root, "clarifications",
                   &out->clarification_count, (void **)&out->clarifications,
                   sizeof(*out->clarifications), error,
                   parse_clarification_wrapper))
    return error != NULL ? error->status : COPPER_R3_ERR_SCHEMA;

  const char **ids = out->requirement_count
                         ? arena_alloc_array(arena, sizeof(*ids),
                                              out->requirement_count)
                         : NULL;
  if (out->requirement_count != 0u && ids == NULL) {
    r3_error(error, COPPER_R3_ERR_MEMORY, SIZE_MAX, "requirements.id",
             "could not allocate duplicate-check storage");
    return COPPER_R3_ERR_MEMORY;
  }
  for (size_t i = 0u; i < out->requirement_count; ++i)
    ids[i] = out->requirements[i].id;
  if (!unique_ids(ids, out->requirement_count, error, "requirements.id"))
    return COPPER_R3_ERR_DUPLICATE;

  ids = out->assumption_count
            ? arena_alloc_array(arena, sizeof(*ids), out->assumption_count)
            : NULL;
  if (out->assumption_count != 0u && ids == NULL) {
    r3_error(error, COPPER_R3_ERR_MEMORY, SIZE_MAX, "assumptions.id",
             "could not allocate duplicate-check storage");
    return COPPER_R3_ERR_MEMORY;
  }
  for (size_t i = 0u; i < out->assumption_count; ++i)
    ids[i] = out->assumptions[i].id;
  if (!unique_ids(ids, out->assumption_count, error, "assumptions.id"))
    return COPPER_R3_ERR_DUPLICATE;

  ids = out->constraint_count
            ? arena_alloc_array(arena, sizeof(*ids), out->constraint_count)
            : NULL;
  if (out->constraint_count != 0u && ids == NULL) {
    r3_error(error, COPPER_R3_ERR_MEMORY, SIZE_MAX, "constraints.id",
             "could not allocate duplicate-check storage");
    return COPPER_R3_ERR_MEMORY;
  }
  for (size_t i = 0u; i < out->constraint_count; ++i)
    ids[i] = out->constraints[i].id;
  if (!unique_ids(ids, out->constraint_count, error, "constraints.id"))
    return COPPER_R3_ERR_DUPLICATE;

  ids = out->clarification_count
            ? arena_alloc_array(arena, sizeof(*ids), out->clarification_count)
            : NULL;
  if (out->clarification_count != 0u && ids == NULL) {
    r3_error(error, COPPER_R3_ERR_MEMORY, SIZE_MAX, "clarifications.id",
             "could not allocate duplicate-check storage");
    return COPPER_R3_ERR_MEMORY;
  }
  for (size_t i = 0u; i < out->clarification_count; ++i)
    ids[i] = out->clarifications[i].id;
  if (!unique_ids(ids, out->clarification_count, error,
                  "clarifications.id"))
    return COPPER_R3_ERR_DUPLICATE;

  size_t design_token = copper_json_object_get(&doc, doc.root, "design");
  if (design_token != R3_NONE) {
    if (!token_is(&doc, design_token, COPPER_JSON_OBJECT)) {
      r3_error(error, COPPER_R3_ERR_TYPE, SIZE_MAX, "design",
               "design must be a copper.design-intent object");
      return COPPER_R3_ERR_TYPE;
    }
    size_t start = doc.tokens[design_token].start;
    size_t end = doc.tokens[design_token].end;
    size_t design_length = end - start;
    char *design_json = (char *)arena_alloc(arena, design_length + 1u);
    if (design_json == NULL) {
      r3_error(error, COPPER_R3_ERR_MEMORY, SIZE_MAX, "design",
               "could not allocate nested design-intent JSON");
      return COPPER_R3_ERR_MEMORY;
    }
    memcpy(design_json, json + start, design_length);
    design_json[design_length] = '\0';
    CopperDesignIntentError design_error;
    CopperDesignIntentStatus design_status = copper_design_intent_parse(
        arena, design_json, design_length, &out->design, &design_error);
    if (design_status != COPPER_INTENT_OK) {
      r3_error(error,
               design_status == COPPER_INTENT_ERR_MEMORY
                   ? COPPER_R3_ERR_MEMORY
                   : COPPER_R3_ERR_SCHEMA,
               design_error.item_index, design_error.field,
               design_error.message != NULL ? design_error.message
                                            : copper_design_intent_status_name(design_status));
      return error != NULL ? error->status : COPPER_R3_ERR_SCHEMA;
    }
    out->has_design = true;
  }
  return COPPER_R3_OK;
}

CopperR3Readiness copper_r3_readiness(const CopperR3Intent *intent) {
  if (intent == NULL)
    return COPPER_R3_INVALID;
  if (!intent->extraction_complete)
    return COPPER_R3_NEEDS_CLARIFICATION;
  for (size_t i = 0u; i < intent->clarification_count; ++i)
    if (intent->clarifications[i].blocking && !intent->clarifications[i].resolved)
      return COPPER_R3_NEEDS_CLARIFICATION;
  for (size_t i = 0u; i < intent->assumption_count; ++i) {
    if (!intent->assumptions[i].required_to_proceed)
      continue;
    if (intent->assumptions[i].state == COPPER_R3_ASSUMPTION_REJECTED)
      return COPPER_R3_HAS_REJECTED_REQUIRED_ASSUMPTIONS;
    if (intent->assumptions[i].state != COPPER_R3_ASSUMPTION_CONFIRMED)
      return COPPER_R3_HAS_UNCONFIRMED_REQUIRED_ASSUMPTIONS;
  }
  return COPPER_R3_READY;
}

const char *copper_r3_status_name(CopperR3Status status) {
  static const char *const names[] = {
      "OK", "ARGUMENT", "JSON", "SCHEMA", "TYPE", "RANGE",
      "DUPLICATE", "MEMORY", "CONFLICT"};
  return (unsigned)status < sizeof(names) / sizeof(names[0]) ? names[status]
                                                              : "UNKNOWN";
}

const char *copper_r3_readiness_name(CopperR3Readiness readiness) {
  static const char *const names[] = {
      "READY", "NEEDS_CLARIFICATION", "UNCONFIRMED_REQUIRED_ASSUMPTIONS",
      "INVALID", "REJECTED_REQUIRED_ASSUMPTIONS"};
  return (unsigned)readiness < sizeof(names) / sizeof(names[0])
             ? names[readiness]
             : "INVALID";
}
