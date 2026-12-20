#include "r5_kicad_drc.h"
#include "json_extractor.h"

#include <string.h>

static bool drc_get_string(const CopperJsonDocument *doc, size_t object,
                           const char *key, Arena *arena, bool required,
                           const char **out) {

  if (!doc || !arena || !key || !out)
    return false;

  *out = NULL;

  size_t token = copper_json_object_get(doc, object, key);

  if (token == COPPER_JSON_NO_TOKEN)
    return !required;

  return copper_json_token_string(doc, token, arena, out);
}

static bool drc_get_bool(const CopperJsonDocument *doc, size_t object,
                         const char *key, bool default_value, bool *out) {

  if (!doc || !out)
    return false;

  size_t token = copper_json_object_get(doc, object, key);

  if (token == COPPER_JSON_NO_TOKEN) {
    *out = default_value;
    return true;
  }

  return copper_json_token_bool(doc, token, out);
}

static bool drc_parse_position(const CopperJsonDocument *doc, size_t object,
                               int64_t scale, bool required, G2Point *out,
                               bool *has_position) {

  if (!doc || !out || !has_position)
    return false;

  size_t pos = copper_json_object_get(doc, object, "pos");

  *has_position = false;

  if (pos == COPPER_JSON_NO_TOKEN)
    return !required;

  if (doc->tokens[pos].type != COPPER_JSON_OBJECT)
    return false;

  size_t xt = copper_json_object_get(doc, pos, "x");

  size_t yt = copper_json_object_get(doc, pos, "y");

  if (xt == COPPER_JSON_NO_TOKEN || yt == COPPER_JSON_NO_TOKEN)
    return false;

  if (!copper_json_token_scaled_i64(doc, xt, scale, &out->x))
    return false;

  if (!copper_json_token_scaled_i64(doc, yt, scale, &out->y))
    return false;

  if (out->x < -G2_COORD_MAX_NM || out->x > G2_COORD_MAX_NM ||
      out->y < -G2_COORD_MAX_NM || out->y > G2_COORD_MAX_NM)
    return false;

  *has_position = true;
  return true;
}

static R5KicadDrcStatus drc_parse_item(const CopperJsonDocument *doc,
                                       size_t token, int64_t scale,
                                       Arena *arena, R5KicadDrcItem *out) {

  if (!doc || !arena || !out || token >= doc->token_count ||
      doc->tokens[token].type != COPPER_JSON_OBJECT)
    return R5_KICAD_DRC_ERR_SCHEMA;

  memset(out, 0, sizeof(*out));

  if (!drc_get_string(doc, token, "uuid", arena, true, &out->uuid) ||
      !drc_get_string(doc, token, "description", arena, true,
                      &out->description))
    return R5_KICAD_DRC_ERR_SCHEMA;

  if (!drc_parse_position(doc, token, scale, true, &out->position,
                          &out->has_position))
    return R5_KICAD_DRC_ERR_RANGE;

  return R5_KICAD_DRC_OK;
}

static R5KicadDrcSeverity drc_severity_from_string(const char *severity) {

  if (!severity)
    return R5_DRC_SEVERITY_UNKNOWN;

  if (strcmp(severity, "error") == 0)
    return R5_DRC_SEVERITY_ERROR;

  if (strcmp(severity, "warning") == 0)
    return R5_DRC_SEVERITY_WARNING;

  return R5_DRC_SEVERITY_UNKNOWN;
}

static R5KicadDrcStatus drc_parse_finding(const CopperJsonDocument *doc,
                                          size_t token, R5KicadDrcDomain domain,
                                          int64_t scale, Arena *arena,
                                          R5KicadDrcReport *report,
                                          R5KicadDrcFinding *out) {

  if (!doc || !arena || !report || !out || token >= doc->token_count ||
      doc->tokens[token].type != COPPER_JSON_OBJECT)
    return R5_KICAD_DRC_ERR_SCHEMA;

  memset(out, 0, sizeof(*out));

  out->domain = domain;

  if (!drc_get_string(doc, token, "type", arena, true, &out->type) ||
      !drc_get_string(doc, token, "description", arena, true,
                      &out->description) ||
      !drc_get_string(doc, token, "layer", arena, false, &out->layer) ||
      !drc_get_string(doc, token, "comment", arena, false, &out->comment))
    return R5_KICAD_DRC_ERR_SCHEMA;

  if (!drc_get_bool(doc, token, "excluded", false, &out->excluded))
    return R5_KICAD_DRC_ERR_SCHEMA;

  const char *severity_text = NULL;

  if (!drc_get_string(doc, token, "severity", arena, true, &severity_text))
    return R5_KICAD_DRC_ERR_SCHEMA;

  out->severity = drc_severity_from_string(severity_text);

  if (!drc_parse_position(doc, token, scale, false, &out->position,
                          &out->has_position))
    return R5_KICAD_DRC_ERR_RANGE;

  size_t items_token = copper_json_object_get(doc, token, "items");

  if (items_token == COPPER_JSON_NO_TOKEN ||
      doc->tokens[items_token].type != COPPER_JSON_ARRAY)
    return R5_KICAD_DRC_ERR_SCHEMA;

  out->item_count = doc->tokens[items_token].child_count;

  if (out->item_count != 0u) {

    out->items = (R5KicadDrcItem *)arena_alloc_array(arena, sizeof(*out->items),
                                                     out->item_count);

    if (!out->items)
      return R5_KICAD_DRC_ERR_MEMORY;

    for (size_t i = 0; i < out->item_count; ++i) {

      size_t item_token = copper_json_array_at(doc, items_token, i);

      R5KicadDrcStatus status =
          drc_parse_item(doc, item_token, scale, arena, &out->items[i]);

      if (status != R5_KICAD_DRC_OK)
        return status;
    }
  }

  if (out->excluded) {
    ++report->excluded_count;
  } else if (out->severity == R5_DRC_SEVERITY_ERROR) {
    ++report->error_count;
  } else if (out->severity == R5_DRC_SEVERITY_WARNING) {
    ++report->warning_count;
  }

  if (out->severity == R5_DRC_SEVERITY_UNKNOWN)
    ++report->unknown_severity_count;

  return R5_KICAD_DRC_OK;
}

static bool drc_coordinate_scale(const char *units,
                                 R5KicadCoordinateUnit *out_unit,
                                 int64_t *out_scale) {

  if (!units || !out_unit || !out_scale)
    return false;

  if (strcmp(units, "mm") == 0) {
    *out_unit = R5_DRC_UNITS_MM;
    *out_scale = INT64_C(1000000);
    return true;
  }

  if (strcmp(units, "mils") == 0) {
    *out_unit = R5_DRC_UNITS_MILS;
    *out_scale = INT64_C(25400);
    return true;
  }

  if (strcmp(units, "in") == 0) {
    *out_unit = R5_DRC_UNITS_INCH;
    *out_scale = INT64_C(25400000);
    return true;
  }

  return false;
}

static R5KicadDrcStatus drc_parse_severity_inventory(
    const CopperJsonDocument *doc, size_t root, Arena *arena,
    R5KicadDrcReport *out, bool *has_unknown) {
  if (!doc || !arena || !out || !has_unknown)
    return R5_KICAD_DRC_ERR_ARGUMENT;
  size_t token = copper_json_object_get(doc, root, "included_severities");
  if (token == COPPER_JSON_NO_TOKEN)
    return R5_KICAD_DRC_OK;
  if (token >= doc->token_count || doc->tokens[token].type != COPPER_JSON_ARRAY)
    return R5_KICAD_DRC_ERR_SCHEMA;
  out->severity_inventory_known = true;
  size_t count = doc->tokens[token].child_count;
  for (size_t i = 0; i < count; ++i) {
    size_t item = copper_json_array_at(doc, token, i);
    const char *value = NULL;
    if (item == COPPER_JSON_NO_TOKEN ||
        !copper_json_token_string(doc, item, arena, &value))
      return R5_KICAD_DRC_ERR_SCHEMA;
    if (strcmp(value, "error") == 0)
      out->includes_error = true;
    else if (strcmp(value, "warning") == 0)
      out->includes_warning = true;
    else if (strcmp(value, "exclusion") == 0)
      out->includes_exclusion = true;
    else
      *has_unknown = true;
  }
  return R5_KICAD_DRC_OK;
}

static R5KicadDrcStatus drc_parse_ignored_checks(
    const CopperJsonDocument *doc, size_t root, Arena *arena,
    R5KicadDrcReport *out) {
  if (!doc || !arena || !out)
    return R5_KICAD_DRC_ERR_ARGUMENT;
  size_t token = copper_json_object_get(doc, root, "ignored_checks");
  if (token == COPPER_JSON_NO_TOKEN)
    return R5_KICAD_DRC_OK;
  if (token >= doc->token_count || doc->tokens[token].type != COPPER_JSON_ARRAY)
    return R5_KICAD_DRC_ERR_SCHEMA;
  out->ignored_check_inventory_known = true;
  size_t count = doc->tokens[token].child_count;
  if (count > SIZE_MAX / sizeof(*out->ignored_checks))
    return R5_KICAD_DRC_ERR_RANGE;
  if (count != 0u) {
    out->ignored_checks = (R5KicadIgnoredCheck *)arena_alloc_array(
        arena, sizeof(*out->ignored_checks), count);
    if (!out->ignored_checks)
      return R5_KICAD_DRC_ERR_MEMORY;
  }
  for (size_t i = 0; i < count; ++i) {
    size_t item = copper_json_array_at(doc, token, i);
    if (item == COPPER_JSON_NO_TOKEN || item >= doc->token_count ||
        doc->tokens[item].type != COPPER_JSON_OBJECT)
      return R5_KICAD_DRC_ERR_SCHEMA;
    R5KicadIgnoredCheck *check = &out->ignored_checks[i];
    memset(check, 0, sizeof(*check));
    if (!drc_get_string(doc, item, "key", arena, true, &check->key) ||
        !drc_get_string(doc, item, "description", arena, true,
                        &check->description))
      return R5_KICAD_DRC_ERR_SCHEMA;
  }
  out->ignored_check_count = count;
  return R5_KICAD_DRC_OK;
}

R5KicadDrcStatus r5_kicad_drc_parse(Arena *arena, const char *json,
                                    size_t json_length, R5KicadDrcReport *out,
                                    R5KicadDrcError *error) {

  if (out)
    memset(out, 0, sizeof(*out));

  if (error) {
    memset(error, 0, sizeof(*error));
    error->finding_index = SIZE_MAX;
    error->item_index = SIZE_MAX;
  }

  if (!arena || !json || !out)
    return R5_KICAD_DRC_ERR_ARGUMENT;

  CopperJsonDocument doc;
  CopperJsonError json_error;

  CopperJsonStatus js =
      copper_json_parse(arena, json, json_length, &doc, &json_error);

  if (js != COPPER_JSON_OK) {
    if (error) {
      error->status = R5_KICAD_DRC_ERR_JSON;
      error->message = json_error.message;
      error->byte_offset = json_error.byte_offset;
    }

    return R5_KICAD_DRC_ERR_JSON;
  }

  if (doc.root >= doc.token_count ||
      doc.tokens[doc.root].type != COPPER_JSON_OBJECT)
    return R5_KICAD_DRC_ERR_SCHEMA;

  const char *schema = NULL;
  const char *source = NULL;
  const char *date = NULL;
  const char *version = NULL;
  const char *units = NULL;

  if (!drc_get_string(&doc, doc.root, "$schema", arena, true, &schema) ||
      !drc_get_string(&doc, doc.root, "source", arena, true, &source) ||
      !drc_get_string(&doc, doc.root, "date", arena, true, &date) ||
      !drc_get_string(&doc, doc.root, "kicad_version", arena, true, &version) ||
      !drc_get_string(&doc, doc.root, "coordinate_units", arena, true, &units)) {
    if (error) {
      error->status = R5_KICAD_DRC_ERR_SCHEMA;
      error->message = "Missing or invalid required KiCad DRC report metadata.";
    }
    return R5_KICAD_DRC_ERR_SCHEMA;
  }

  if (strstr(schema, "/drc.v1.json") == NULL) {
    if (error) {
      error->status = R5_KICAD_DRC_ERR_SCHEMA;
      error->message = "Unsupported KiCad DRC JSON schema URI.";
    }
    return R5_KICAD_DRC_ERR_SCHEMA;
  }

  int64_t scale = 0;

  if (!drc_coordinate_scale(units, &out->coordinate_units, &scale)) {
    if (error) {
      error->status = R5_KICAD_DRC_ERR_RANGE;
      error->message = "Unsupported or invalid KiCad DRC coordinate units.";
    }
    return R5_KICAD_DRC_ERR_RANGE;
  }

  out->schema = schema;
  out->report_type = "KiCad DRC";
  out->source = source;
  out->date = date;
  out->kicad_version = version;
  out->schema_valid = true;
  const char *array_names[3] = {"violations", "unconnected_items",
                                "schematic_parity"};

  const R5KicadDrcDomain domains[3] = {R5_DRC_DOMAIN_VIOLATION,
                                       R5_DRC_DOMAIN_UNCONNECTED,
                                       R5_DRC_DOMAIN_SCHEMATIC_PARITY};

  size_t array_tokens[3];
  size_t total_findings = 0u;

  for (size_t i = 0; i < 3u; ++i) {

    array_tokens[i] = copper_json_object_get(&doc, doc.root, array_names[i]);

    if (array_tokens[i] == COPPER_JSON_NO_TOKEN ||
        array_tokens[i] >= doc.token_count ||
        doc.tokens[array_tokens[i]].type != COPPER_JSON_ARRAY) {
      if (error) {
        error->status = R5_KICAD_DRC_ERR_SCHEMA;
        error->message = "Missing or malformed KiCad DRC findings array.";
      }
      return R5_KICAD_DRC_ERR_SCHEMA;
    }

    size_t count = doc.tokens[array_tokens[i]].child_count;

    if (count > SIZE_MAX - total_findings)
      return R5_KICAD_DRC_ERR_RANGE;

    total_findings += count;

    if (i == 1u)
      out->unconnected_count = count;

    if (i == 2u)
      out->schematic_parity_count = count;
  }

  if (total_findings > SIZE_MAX / sizeof(*out->findings))
    return R5_KICAD_DRC_ERR_RANGE;

  out->findings = (R5KicadDrcFinding *)arena_alloc_array(
      arena, sizeof(*out->findings), total_findings ? total_findings : 1u);

  if (!out->findings)
    return R5_KICAD_DRC_ERR_MEMORY;

  for (size_t a = 0; a < 3u; ++a) {

    size_t count = doc.tokens[array_tokens[a]].child_count;

    for (size_t i = 0; i < count; ++i) {

      size_t token = copper_json_array_at(&doc, array_tokens[a], i);

      R5KicadDrcStatus status =
          drc_parse_finding(&doc, token, domains[a], scale, arena, out,
                            &out->findings[out->finding_count]);

      if (status != R5_KICAD_DRC_OK) {
        if (error) {
          error->status = status;
          error->finding_index = out->finding_count;
          error->message = "Malformed KiCad DRC finding or affected item.";
        }
        return status;
      }

      ++out->finding_count;
    }
  }
  bool unknown_included_severity = false;
  R5KicadDrcStatus metadata_status = drc_parse_severity_inventory(
      &doc, doc.root, arena, out, &unknown_included_severity);
  if (metadata_status != R5_KICAD_DRC_OK) {
    if (error) {
      error->status = metadata_status;
      error->message = "Malformed KiCad DRC severity inventory.";
    }
    return metadata_status;
  }
  metadata_status = drc_parse_ignored_checks(&doc, doc.root, arena, out);
  if (metadata_status != R5_KICAD_DRC_OK) {
    if (error) {
      error->status = metadata_status;
      error->message = "Malformed KiCad DRC ignored-check inventory.";
    }
    return metadata_status;
  }

  out->scope_complete = out->severity_inventory_known && out->includes_error &&
                        out->includes_warning && out->includes_exclusion &&
                        !unknown_included_severity;
  out->complete = true;

  if (out->unknown_severity_count != 0u || !out->scope_complete ||
      !out->ignored_check_inventory_known) {
    if (error) {
      error->status = R5_KICAD_DRC_PARTIAL;
      error->message = "DRC report parsed, but severity or ignored-check scope is incomplete.";
    }
    return R5_KICAD_DRC_PARTIAL;
  }
  if (error) {
    error->status = R5_KICAD_DRC_OK;
    error->message = NULL;
  }
  return R5_KICAD_DRC_OK;
}


const char *r5_kicad_drc_status_name(R5KicadDrcStatus status) {
  switch (status) {
  case R5_KICAD_DRC_OK: return "OK";
  case R5_KICAD_DRC_PARTIAL: return "PARTIAL";
  case R5_KICAD_DRC_ERR_ARGUMENT: return "ERR_ARGUMENT";
  case R5_KICAD_DRC_ERR_JSON: return "ERR_JSON";
  case R5_KICAD_DRC_ERR_SCHEMA: return "ERR_SCHEMA";
  case R5_KICAD_DRC_ERR_RANGE: return "ERR_RANGE";
  case R5_KICAD_DRC_ERR_MEMORY: return "ERR_MEMORY";
  default: return "UNKNOWN_STATUS";
  }
}
