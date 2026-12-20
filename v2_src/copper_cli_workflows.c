#include "copper_cli_workflows.h"

#include "board.h"
#include "catalogue_json.h"
#include "circuit.h"
#include "copper_project.h"
#include "copper_r3.h"
#include "copper_r3_kicad_adapter.h"
#include "copper_r3_pipeline.h"
#include "design_resolver.h"
#include "design_state.h"
#include "engineering_loop_json.h"
#include "filesystem.h"
#include "jlc_catalogue.h"
#include "json_extractor.h"
#include "kicad_asset_resolver.h"
#include "netlist_verify.h"
#include "part_catalogue.h"

#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Implemented by copper_cli.c; used by the check command. */
int copper_cli_user_connectivity_bridge(int argc, char **argv);

#define CLI_WORKFLOW_MAX_CATALOGUES 8u
#define CLI_WORKFLOW_MAX_MODELS 64u
#define CLI_WORKFLOW_MAX_MODEL_PINS 4u
#define CLI_WORKFLOW_MAX_SUPPLIER_CATALOGUES 8u

static const char *arg_value(int argc, char **argv, const char *name) {
  for (int i = 2; i + 1 < argc; ++i)
    if (strcmp(argv[i], name) == 0)
      return argv[i + 1];
  return NULL;
}

static bool token_string(const CopperJsonDocument *doc, size_t object,
                         const char *key, Arena *arena, const char **out,
                         bool required, char *error, size_t error_capacity) {
  size_t token = copper_json_object_get(doc, object, key);
  if (token == COPPER_JSON_NO_TOKEN) {
    if (required)
      (void)snprintf(error, error_capacity, "Missing required string '%s'.",
                     key);
    return !required;
  }
  if (doc->tokens[token].type == COPPER_JSON_NULL) {
    if (required)
      (void)snprintf(error, error_capacity, "'%s' cannot be null.", key);
    return !required;
  }
  if (!copper_json_token_string(doc, token, arena, out) || *out == NULL ||
      (*out)[0] == '\0') {
    (void)snprintf(error, error_capacity, "'%s' must be a non-empty string.",
                   key);
    return false;
  }
  return true;
}

static bool token_i64_required(const CopperJsonDocument *doc, size_t object,
                               const char *key, int64_t *out, char *error,
                               size_t error_capacity) {
  size_t token = copper_json_object_get(doc, object, key);
  if (token == COPPER_JSON_NO_TOKEN ||
      !copper_json_token_i64(doc, token, out)) {
    (void)snprintf(
        error, error_capacity,
        "'%s' must be an explicit integer (null/default is not allowed).", key);
    return false;
  }
  return true;
}

static bool token_bool_optional(const CopperJsonDocument *doc, size_t object,
                                const char *key, bool fallback, bool *out,
                                char *error, size_t error_capacity) {
  size_t token = copper_json_object_get(doc, object, key);
  if (token == COPPER_JSON_NO_TOKEN) {
    *out = fallback;
    return true;
  }
  if (!copper_json_token_bool(doc, token, out)) {
    (void)snprintf(error, error_capacity, "'%s' must be a boolean.", key);
    return false;
  }
  return true;
}

static bool path_has_csv_extension(const char *path) {
  if (path == NULL)
    return false;
  size_t length = strlen(path);
  if (length < 4u)
    return false;
  const char *suffix = path + length - 4u;
  return suffix[0] == '.' && tolower((unsigned char)suffix[1]) == 'c' &&
         tolower((unsigned char)suffix[2]) == 's' &&
         tolower((unsigned char)suffix[3]) == 'v';
}

static bool catalogue_csv_cache_path(const char *project_root,
                                     const char *csv_path, char delimiter,
                                     const char *const *maps, size_t map_count,
                                     char out[FS_PATH_MAX],
                                     char digest_out[FS_SHA256_HEX_SIZE]) {
  char cache_dir[FS_PATH_MAX];
  char source_digest[FS_SHA256_HEX_SIZE];
  char cache_key[FS_PATH_MAX * 8u];
  size_t used = 0u;
  int written;
  if (fs_sha256_file_hex(csv_path, source_digest) != FS_OK)
    return false;
  written = snprintf(cache_key, sizeof(cache_key),
                     "normalizer=catalogue-csv-v2\nsource=%s\npath=%s\ndelimiter=%u\n",
                     source_digest, csv_path, (unsigned char)delimiter);
  if (written < 0 || (size_t)written >= sizeof(cache_key))
    return false;
  used = (size_t)written;
  for (size_t i = 0u; i < map_count; ++i) {
    if (maps == NULL || maps[i] == NULL || strlen(maps[i]) > 256u)
      return false;
    written = snprintf(cache_key + used, sizeof(cache_key) - used,
                       "map=%s\n", maps[i]);
    if (written < 0 || (size_t)written >= sizeof(cache_key) - used)
      return false;
    used += (size_t)written;
  }
  unsigned char cache_hash[FS_SHA256_SIZE];
  fs_sha256_bytes(cache_key, used, cache_hash);
  fs_sha256_hex(cache_hash, digest_out);
  if (fs_path_join(cache_dir, sizeof(cache_dir), project_root,
                   ".copper/derived/catalogues") != FS_OK ||
      fs_create_directories(cache_dir) != FS_OK)
    return false;
  char filename[80];
  written = snprintf(filename, sizeof(filename), "%s.json", digest_out);
  return written > 0 && (size_t)written < sizeof(filename) &&
         fs_path_join(out, FS_PATH_MAX, cache_dir, filename) == FS_OK;
}

static bool parse_catalogue_csv_options(
    const CopperJsonDocument *doc, size_t entry, Arena *arena, char *delimiter,
    const char *const **maps_out, size_t *map_count_out, char *error_text,
    size_t error_capacity) {
  size_t token = copper_json_object_get(doc, entry, "delimiter");
  *delimiter = ',';
  if (token != COPPER_JSON_NO_TOKEN) {
    const char *text = NULL;
    if (!copper_json_token_string(doc, token, arena, &text) || text == NULL) {
      (void)snprintf(error_text, error_capacity,
                     "catalogue delimiter must be comma, semicolon or tab.");
      return false;
    }
    if (strcmp(text, "comma") == 0) *delimiter = ',';
    else if (strcmp(text, "semicolon") == 0) *delimiter = ';';
    else if (strcmp(text, "tab") == 0) *delimiter = '\t';
    else {
      (void)snprintf(error_text, error_capacity,
                     "catalogue delimiter '%s' must be comma, semicolon or tab.",
                     text);
      return false;
    }
  }
  token = copper_json_object_get(doc, entry, "maps");
  *maps_out = NULL;
  *map_count_out = 0u;
  if (token == COPPER_JSON_NO_TOKEN) return true;
  if (doc->tokens[token].type != COPPER_JSON_ARRAY ||
      doc->tokens[token].child_count > 64u) {
    (void)snprintf(error_text, error_capacity,
                   "catalogue maps must be an array of at most 64 field=header strings.");
    return false;
  }
  size_t count = doc->tokens[token].child_count;
  const char **maps = count ? (const char **)arena_alloc_array(
                                  arena, sizeof(*maps), count) : NULL;
  if (count && maps == NULL) {
    (void)snprintf(error_text, error_capacity,
                   "out of memory parsing catalogue CSV mappings.");
    return false;
  }
  for (size_t i = 0u; i < count; ++i) {
    size_t map_token = copper_json_array_at(doc, token, i);
    if (!copper_json_token_string(doc, map_token, arena, &maps[i]) ||
        maps[i] == NULL || strchr(maps[i], '=') == NULL ||
        strlen(maps[i]) > 256u) {
      (void)snprintf(error_text, error_capacity,
                     "catalogue maps[%zu] must be a field=header string.", i);
      return false;
    }
  }
  *maps_out = maps;
  *map_count_out = count;
  return true;
}

static bool path_from_project(const char *root, const char *configured,
                              char *out, size_t out_capacity) {
  char joined[FS_PATH_MAX];
  const char *candidate = configured;
  if (configured == NULL || configured[0] == '\0')
    return false;
  if (!fs_path_is_absolute(configured)) {
    if (fs_path_join(joined, sizeof(joined), root, configured) != FS_OK)
      return false;
    candidate = joined;
  }
  if (fs_path_absolute(out, out_capacity, candidate) != FS_OK)
    return false;
  return fs_file_exists(out);
}

static const char *directory_from_project(Arena *arena, const char *root,
                                          const char *configured) {
  char joined[FS_PATH_MAX];
  char absolute[FS_PATH_MAX];
  const char *candidate = configured;
  if (configured == NULL || configured[0] == '\0')
    return NULL;
  if (!fs_path_is_absolute(configured)) {
    if (fs_path_join(joined, sizeof(joined), root, configured) != FS_OK)
      return NULL;
    candidate = joined;
  }
  if (fs_path_absolute(absolute, sizeof(absolute), candidate) != FS_OK ||
      !fs_directory_exists(absolute))
    return NULL;
  size_t length = strlen(absolute);
  char *copy = (char *)arena_alloc(arena, length + 1u);
  if (copy == NULL)
    return NULL;
  memcpy(copy, absolute, length + 1u);
  return copy;
}

static CircuitElementKind parse_element_kind(const char *text) {
  if (strcmp(text, "resistor") == 0)
    return CIRCUIT_RESISTOR;
  if (strcmp(text, "capacitor") == 0)
    return CIRCUIT_CAPACITOR;
  if (strcmp(text, "inductor") == 0)
    return CIRCUIT_INDUCTOR;
  if (strcmp(text, "voltage_source") == 0)
    return CIRCUIT_VOLTAGE_SOURCE;
  if (strcmp(text, "current_source") == 0)
    return CIRCUIT_CURRENT_SOURCE;
  return CIRCUIT_ELEMENT_INVALID;
}

static bool workflow_current_date_utc(char out[11]) {
  time_t now = time(NULL);
  struct tm utc;
  if (now == (time_t)-1 || out == NULL)
    return false;
#ifdef _WIN32
  if (gmtime_s(&utc, &now) != 0)
    return false;
#else
  struct tm *utc_value = gmtime(&now);
  if (utc_value == NULL)
    return false;
  utc = *utc_value;
#endif
  int written = snprintf(out, 11u, "%04d-%02d-%02d", utc.tm_year + 1900,
                         utc.tm_mon + 1, utc.tm_mday);
  return written == 10;
}

typedef struct CliBuildConfig {
  const char *r3_path;
  int64_t board_width_nm;
  int64_t board_height_nm;
  uint32_t maximum_components;
  bool require_verified_identity;
  const char *symbol_root;
  const char *footprint_root;
  const char *copper_asset_root;
  PartCatalogue *catalogues;
  DesignCatalogueView *catalogue_views;
  size_t catalogue_count;
  CopperDesignPipelineModelTemplate *models;
  size_t model_count;
  JlcCatalogue *jlc_catalogues;
  const JlcCatalogue **jlc_catalogue_views;
  size_t supplier_catalogue_count;
} CliBuildConfig;

static bool parse_build_config(Arena *arena, const char *json,
                               size_t json_length, const char *project_root,
                               CliBuildConfig *out, char *error_text,
                               size_t error_capacity) {
  static const char *const root_keys[] = {
      "schema", "schema_version", "r3_intent",
      "board",  "catalogues",     "supplier_catalogues",
      "assets", "models",         "require_verified_identity"};
  static const char *const board_keys[] = {"width_nm", "height_nm",
                                           "maximum_components"};
  static const char *const catalogue_keys[] = {"path", "source", "name",
                                               "priority", "delimiter", "maps"};
  static const char *const asset_keys[] = {"symbol_root", "footprint_root",
                                           "copper_asset_root"};
  static const char *const model_keys[] = {"reference", "model_id", "element",
                                           "pins", "use_intent_value"};
  static const char *const supplier_catalogue_keys[] = {
      "provider", "path", "max_availability_age_days"};
  CopperJsonDocument doc;
  CopperJsonError json_error;
  size_t board_token, catalogues_token, assets_token, models_token, token;
  size_t supplier_catalogues_token;
  const char *schema = NULL;
  int64_t schema_version = 0;
  memset(out, 0, sizeof(*out));
  if (copper_json_parse(arena, json, json_length, &doc, &json_error) !=
      COPPER_JSON_OK) {
    (void)snprintf(error_text, error_capacity,
                   "Build config JSON %s at line %zu column %zu.",
                   json_error.message ? json_error.message : "invalid",
                   json_error.line, json_error.column);
    return false;
  }
  if (doc.root == COPPER_JSON_NO_TOKEN ||
      doc.tokens[doc.root].type != COPPER_JSON_OBJECT ||
      !copper_json_object_keys_allowed(&doc, doc.root, root_keys,
                                       sizeof(root_keys) /
                                           sizeof(root_keys[0]))) {
    (void)snprintf(error_text, error_capacity,
                   "Build config root must be an object with only supported "
                   "schema-v1 keys.");
    return false;
  }
  if (!token_string(&doc, doc.root, "schema", arena, &schema, true, error_text,
                    error_capacity) ||
      strcmp(schema, "copper.build-config") != 0 ||
      !token_i64_required(&doc, doc.root, "schema_version", &schema_version,
                          error_text, error_capacity) ||
      schema_version != 1) {
    if (error_text[0] == '\0')
      (void)snprintf(error_text, error_capacity,
                     "Expected schema copper.build-config version 1.");
    return false;
  }
  if (!token_string(&doc, doc.root, "r3_intent", arena, &out->r3_path, true,
                    error_text, error_capacity))
    return false;

  board_token = copper_json_object_get(&doc, doc.root, "board");
  if (board_token == COPPER_JSON_NO_TOKEN ||
      doc.tokens[board_token].type != COPPER_JSON_OBJECT ||
      !copper_json_object_keys_allowed(&doc, board_token, board_keys,
                                       sizeof(board_keys) /
                                           sizeof(board_keys[0]))) {
    (void)snprintf(
        error_text, error_capacity,
        "'board' must contain explicit width_nm and height_nm fields.");
    return false;
  }
  if (!token_i64_required(&doc, board_token, "width_nm", &out->board_width_nm,
                          error_text, error_capacity) ||
      !token_i64_required(&doc, board_token, "height_nm", &out->board_height_nm,
                          error_text, error_capacity))
    return false;
  if (out->board_width_nm <= 0 || out->board_height_nm <= 0) {
    (void)snprintf(error_text, error_capacity,
                   "Board dimensions must be positive integer nanometres.");
    return false;
  }
  out->maximum_components = 64u;
  token = copper_json_object_get(&doc, board_token, "maximum_components");
  if (token != COPPER_JSON_NO_TOKEN) {
    int64_t maximum = 0;
    if (!copper_json_token_i64(&doc, token, &maximum) || maximum < 1 ||
        maximum > 64) {
      (void)snprintf(
          error_text, error_capacity,
          "board.maximum_components must be an integer from 1 to 64.");
      return false;
    }
    out->maximum_components = (uint32_t)maximum;
  }

  catalogues_token = copper_json_object_get(&doc, doc.root, "catalogues");
  if (catalogues_token == COPPER_JSON_NO_TOKEN ||
      doc.tokens[catalogues_token].type != COPPER_JSON_ARRAY ||
      doc.tokens[catalogues_token].child_count > CLI_WORKFLOW_MAX_CATALOGUES) {
    (void)snprintf(error_text, error_capacity,
                   "'catalogues' must list up to %u explicit catalogue files.",
                   (unsigned)CLI_WORKFLOW_MAX_CATALOGUES);
    return false;
  }
  size_t explicit_count = doc.tokens[catalogues_token].child_count;
  char default_catalogue[FS_PATH_MAX] = {0}, default_roots[FS_PATH_MAX] = {0};
  bool has_default = fs_path_join(default_catalogue, sizeof(default_catalogue),
      project_root, ".copper/catalogues/kicad.parts.sx") == FS_OK &&
      fs_path_join(default_roots, sizeof(default_roots), project_root,
                   ".copper/catalogues/roots.sx") == FS_OK &&
      fs_file_exists(default_catalogue) && fs_file_exists(default_roots);
  if (has_default) {
    char effective[FS_PATH_MAX];
    if (fs_path_join(effective, sizeof(effective), project_root,
                     ".copper/catalogues/effective.parts.sx") == FS_OK && fs_file_exists(effective)) {
      memcpy(default_catalogue, effective, strlen(effective) + 1u);
    }
  }
  bool add_default = has_default && explicit_count < CLI_WORKFLOW_MAX_CATALOGUES;
  out->catalogue_count = explicit_count + (add_default ? 1u : 0u);
  if (!out->catalogue_count) {
    (void)snprintf(error_text, error_capacity,
                   "No catalogue. Run copper initialize or supply an explicit catalogue.");
    return false;
  }
  out->catalogues = (PartCatalogue *)arena_alloc_array(
      arena, sizeof(*out->catalogues), out->catalogue_count);
  out->catalogue_views = (DesignCatalogueView *)arena_alloc_array(
      arena, sizeof(*out->catalogue_views), out->catalogue_count);
  if (!out->catalogues || !out->catalogue_views) {
    (void)snprintf(error_text, error_capacity,
                   "Out of memory for catalogue configuration.");
    return false;
  }
  memset(out->catalogues, 0, sizeof(*out->catalogues) * out->catalogue_count);
  memset(out->catalogue_views, 0,
         sizeof(*out->catalogue_views) * out->catalogue_count);
  for (size_t i = 0u; i < explicit_count; ++i) {
    size_t entry = copper_json_array_at(&doc, catalogues_token, i);
    const char *catalogue_path = NULL, *source_text = NULL, *name = NULL;
    int64_t priority = 0;
    if (entry == COPPER_JSON_NO_TOKEN ||
        doc.tokens[entry].type != COPPER_JSON_OBJECT ||
        !copper_json_object_keys_allowed(&doc, entry, catalogue_keys,
                                         sizeof(catalogue_keys) /
                                             sizeof(catalogue_keys[0])) ||
        !token_string(&doc, entry, "path", arena, &catalogue_path, true,
                      error_text, error_capacity) ||
        !token_string(&doc, entry, "source", arena, &source_text, true,
                      error_text, error_capacity) ||
        !token_string(&doc, entry, "name", arena, &name, true, error_text,
                      error_capacity))
      return false;
    char resolved_path[FS_PATH_MAX];
    if (!path_from_project(project_root, catalogue_path, resolved_path,
                           sizeof(resolved_path))) {
      (void)snprintf(error_text, error_capacity,
                     "Catalogue path does not exist or is invalid: %s",
                     catalogue_path);
      return false;
    }
    DesignCatalogueSource source;
    if (strcmp(source_text, "kicad") == 0)
      source = DESIGN_CATALOGUE_KICAD;
    else if (strcmp(source_text, "user") == 0)
      source = DESIGN_CATALOGUE_USER;
    else if (strcmp(source_text, "supplier") == 0)
      source = DESIGN_CATALOGUE_SUPPLIER;
    else {
      (void)snprintf(error_text, error_capacity,
                     "Catalogue source '%s' must be kicad, user or supplier.",
                     source_text);
      return false;
    }
    token = copper_json_object_get(&doc, entry, "priority");
    priority = design_catalogue_default_priority(source);
    if (token != COPPER_JSON_NO_TOKEN &&
        (!copper_json_token_i64(&doc, token, &priority) ||
         priority < INT32_MIN || priority > INT32_MAX)) {
      (void)snprintf(
          error_text, error_capacity,
          "catalogues[%zu].priority must be a 32-bit signed integer.", i);
      return false;
    }
    if (add_default && strcmp(resolved_path, default_catalogue) == 0)
      has_default = false; /* same file already explicitly listed */
    const char *parse_path = resolved_path;
    char csv_cache_path[FS_PATH_MAX];
    if (path_has_csv_extension(resolved_path)) {
      char delimiter = ',';
      const char *const *maps = NULL;
      size_t map_count = 0u;
      char csv_digest[65];
      if (!parse_catalogue_csv_options(&doc, entry, arena, &delimiter,
                                       &maps, &map_count, error_text,
                                       error_capacity) ||
          !catalogue_csv_cache_path(project_root, resolved_path, delimiter,
                                    maps, map_count, csv_cache_path,
                                    csv_digest)) {
        if (error_text[0] == '\0')
          (void)snprintf(error_text, error_capacity,
                         "Could not prepare content-addressed CSV catalogue cache.");
        return false;
      }
      if (!fs_file_exists(csv_cache_path)) {
        size_t imported_rows = 0u;
        const char *import_message = NULL;
        if (!copper_catalogue_csv_import(resolved_path, csv_cache_path,
                                         delimiter, maps, map_count,
                                         &imported_rows, &import_message)) {
          (void)snprintf(error_text, error_capacity,
                         "CSV catalogue '%.150s' could not be normalized: %.220s.",
                         resolved_path,
                         import_message ? import_message : "import failed");
          return false;
        }
        printf("CSV catalogue normalized: %s (%zu rows, sha256 %.12s)\n",
               resolved_path, imported_rows, csv_digest);
      } else {
        printf("CSV catalogue cache reused: %s (sha256 %.12s)\n",
               resolved_path, csv_digest);
      }
      parse_path = csv_cache_path;
    }
    PartCatalogueError parse_error;
    if (part_catalogue_parse_file(arena, parse_path, &out->catalogues[i],
                                  &parse_error) != PART_CATALOGUE_OK) {
      (void)snprintf(error_text, error_capacity,
                     "Catalogue '%.180s' failed: %s (%.220s).", parse_path,
                     part_catalogue_status_name(parse_error.code),
                     parse_error.message ? parse_error.message : "parse error");
      return false;
    }
    out->catalogue_views[i].catalogue = &out->catalogues[i];
    out->catalogue_views[i].source = source;
    out->catalogue_views[i].name = name;
    out->catalogue_views[i].priority = (int32_t)priority;
  }

  if (add_default && has_default) {
    PartCatalogueError pe = {0};
    if (part_catalogue_parse_file(arena, default_catalogue,
                                  &out->catalogues[explicit_count], &pe) != PART_CATALOGUE_OK) {
      (void)snprintf(error_text, error_capacity, "Default KiCad catalogue invalid: %.220s",
                     pe.message ? pe.message : "parse failure");
      return false;
    }
    out->catalogue_views[explicit_count].catalogue = &out->catalogues[explicit_count];
    out->catalogue_views[explicit_count].source = DESIGN_CATALOGUE_KICAD;
    out->catalogue_views[explicit_count].name = "initialized-kicad-cad-only";
    out->catalogue_views[explicit_count].priority = design_catalogue_default_priority(DESIGN_CATALOGUE_KICAD);
  } else if (add_default) {
    out->catalogue_count = explicit_count;
  }

  supplier_catalogues_token =
      copper_json_object_get(&doc, doc.root, "supplier_catalogues");
  if (supplier_catalogues_token != COPPER_JSON_NO_TOKEN) {
    if (doc.tokens[supplier_catalogues_token].type != COPPER_JSON_ARRAY ||
        doc.tokens[supplier_catalogues_token].child_count >
            CLI_WORKFLOW_MAX_SUPPLIER_CATALOGUES) {
      (void)snprintf(error_text, error_capacity,
                     "'supplier_catalogues' must be an array with at most %u "
                     "offline supplier catalogues.",
                     (unsigned)CLI_WORKFLOW_MAX_SUPPLIER_CATALOGUES);
      return false;
    }
    out->supplier_catalogue_count =
        doc.tokens[supplier_catalogues_token].child_count;
    out->jlc_catalogues = (JlcCatalogue *)arena_alloc_array(
        arena, sizeof(*out->jlc_catalogues),
        out->supplier_catalogue_count ? out->supplier_catalogue_count : 1u);
    out->jlc_catalogue_views = (const JlcCatalogue **)arena_alloc_array(
        arena, sizeof(*out->jlc_catalogue_views),
        out->supplier_catalogue_count ? out->supplier_catalogue_count : 1u);
    if (!out->jlc_catalogues || !out->jlc_catalogue_views) {
      (void)snprintf(error_text, error_capacity,
                     "Out of memory for supplier catalogue configuration.");
      return false;
    }
    memset(out->jlc_catalogues, 0,
           sizeof(*out->jlc_catalogues) * out->supplier_catalogue_count);
    memset(out->jlc_catalogue_views, 0,
           sizeof(*out->jlc_catalogue_views) * out->supplier_catalogue_count);
    char today[11];
    if (out->supplier_catalogue_count != 0u &&
        !workflow_current_date_utc(today)) {
      (void)snprintf(error_text, error_capacity,
                     "Could not determine UTC date for supplier snapshot "
                     "freshness checks.");
      return false;
    }
    for (size_t i = 0u; i < out->supplier_catalogue_count; ++i) {
      size_t entry = copper_json_array_at(&doc, supplier_catalogues_token, i);
      const char *provider = NULL, *catalogue_path = NULL;
      int64_t max_age = 0;
      if (entry == COPPER_JSON_NO_TOKEN ||
          doc.tokens[entry].type != COPPER_JSON_OBJECT ||
          !copper_json_object_keys_allowed(
              &doc, entry, supplier_catalogue_keys,
              sizeof(supplier_catalogue_keys) /
                  sizeof(supplier_catalogue_keys[0])) ||
          !token_string(&doc, entry, "provider", arena, &provider, true,
                        error_text, error_capacity) ||
          !token_string(&doc, entry, "path", arena, &catalogue_path, true,
                        error_text, error_capacity) ||
          !token_i64_required(&doc, entry, "max_availability_age_days",
                              &max_age, error_text, error_capacity))
        return false;
      if (strcmp(provider, "jlcpcb") != 0) {
        (void)snprintf(error_text, error_capacity,
                       "supplier_catalogues[%zu].provider '%s' is unsupported; "
                       "currently use 'jlcpcb'.",
                       i, provider);
        return false;
      }
      if (max_age < 1 || max_age > 3650) {
        (void)snprintf(error_text, error_capacity,
                       "supplier_catalogues[%zu].max_availability_age_days "
                       "must be 1..3650.",
                       i);
        return false;
      }
      char resolved_path[FS_PATH_MAX];
      if (!path_from_project(project_root, catalogue_path, resolved_path,
                             sizeof(resolved_path))) {
        (void)snprintf(
            error_text, error_capacity,
            "Supplier catalogue path does not exist or is invalid: %s",
            catalogue_path);
        return false;
      }
      JlcCatalogueStatus supplier_status =
          jlc_catalogue_load(resolved_path, arena, today, (uint32_t)max_age,
                             &out->jlc_catalogues[i]);
      if (supplier_status != JLC_CATALOGUE_OK) {
        (void)snprintf(error_text, error_capacity,
                       "Offline JLC catalogue '%.180s' failed: %s.",
                       resolved_path,
                       jlc_catalogue_status_name(supplier_status));
        return false;
      }
      out->jlc_catalogue_views[i] = &out->jlc_catalogues[i];
    }
  }

  assets_token = copper_json_object_get(&doc, doc.root, "assets");
  if (assets_token != COPPER_JSON_NO_TOKEN) {
    if (doc.tokens[assets_token].type != COPPER_JSON_OBJECT ||
        !copper_json_object_keys_allowed(&doc, assets_token, asset_keys,
                                         sizeof(asset_keys) /
                                             sizeof(asset_keys[0]))) {
      (void)snprintf(error_text, error_capacity,
                     "'assets' must be an object with only symbol_root, "
                     "footprint_root and copper_asset_root.");
      return false;
    }
    const char *field_names[3] = {"symbol_root", "footprint_root",
                                  "copper_asset_root"};
    const char **fields[3] = {&out->symbol_root, &out->footprint_root,
                              &out->copper_asset_root};
    for (size_t i = 0u; i < 3u; ++i) {
      token = copper_json_object_get(&doc, assets_token, field_names[i]);
      if (token == COPPER_JSON_NO_TOKEN ||
          doc.tokens[token].type == COPPER_JSON_NULL)
        continue;
      if (!copper_json_token_string(&doc, token, arena, fields[i]) ||
          *fields[i] == NULL || (*fields[i])[0] == '\0') {
        (void)snprintf(error_text, error_capacity,
                       "assets.%s must be a non-empty path or null.",
                       field_names[i]);
        return false;
      }
    }
  }
  /* Discovered roots are local hints, never override explicitly configured paths. */
  if (fs_file_exists(default_roots)) {
    IRNode *rr = ir_parse_file(arena, default_roots, NULL);
    const IRNode *rh = ir_list_head(rr);
    if (rh && rh->kind == IR_NODE_ATOM && strcmp(rh->text, "copper_cad_roots_v1") == 0) {
      const IRNode *sr = ir_child_at(ir_list_find(rr, "symbols"), 1);
      const IRNode *fr = ir_child_at(ir_list_find(rr, "footprints"), 1);
      if (!out->symbol_root && sr && sr->kind == IR_NODE_STRING) out->symbol_root = sr->text;
      if (!out->footprint_root && fr && fr->kind == IR_NODE_STRING) out->footprint_root = fr->text;
    }
  }
  if (!token_bool_optional(&doc, doc.root, "require_verified_identity", false,
                           &out->require_verified_identity, error_text,
                           error_capacity))
    return false;

  models_token = copper_json_object_get(&doc, doc.root, "models");
  if (models_token == COPPER_JSON_NO_TOKEN ||
      doc.tokens[models_token].type != COPPER_JSON_ARRAY ||
      doc.tokens[models_token].child_count > CLI_WORKFLOW_MAX_MODELS) {
    (void)snprintf(
        error_text, error_capacity,
        "'models' must be an array with at most %u explicit model templates.",
        (unsigned)CLI_WORKFLOW_MAX_MODELS);
    return false;
  }
  out->model_count = doc.tokens[models_token].child_count;
  out->models = (CopperDesignPipelineModelTemplate *)arena_alloc_array(
      arena, sizeof(*out->models), out->model_count ? out->model_count : 1u);
  if (!out->models) {
    (void)snprintf(error_text, error_capacity,
                   "Out of memory for model templates.");
    return false;
  }
  memset(out->models, 0,
         sizeof(*out->models) * (out->model_count ? out->model_count : 1u));
  for (size_t i = 0u; i < out->model_count; ++i) {
    size_t entry = copper_json_array_at(&doc, models_token, i);
    const char *reference = NULL, *model_id = NULL, *element = NULL;
    bool use_intent_value = false;
    if (entry == COPPER_JSON_NO_TOKEN ||
        doc.tokens[entry].type != COPPER_JSON_OBJECT ||
        !copper_json_object_keys_allowed(&doc, entry, model_keys,
                                         sizeof(model_keys) /
                                             sizeof(model_keys[0])) ||
        !token_string(&doc, entry, "element", arena, &element, true, error_text,
                      error_capacity) ||
        !token_bool_optional(&doc, entry, "use_intent_value", false,
                             &use_intent_value, error_text, error_capacity))
      return false;
    if (!token_string(&doc, entry, "reference", arena, &reference, false,
                      error_text, error_capacity) ||
        !token_string(&doc, entry, "model_id", arena, &model_id, false,
                      error_text, error_capacity))
      return false;
    if ((!reference || !reference[0]) && (!model_id || !model_id[0])) {
      (void)snprintf(error_text, error_capacity,
                     "models[%zu] needs reference and/or model_id selector.",
                     i);
      return false;
    }
    if (!use_intent_value) {
      (void)snprintf(error_text, error_capacity,
                     "models[%zu] must set use_intent_value=true in config v1; "
                     "no source defaults are inferred.",
                     i);
      return false;
    }
    CircuitElementKind kind = parse_element_kind(element);
    if (kind == CIRCUIT_ELEMENT_INVALID) {
      (void)snprintf(
          error_text, error_capacity,
          "models[%zu].element '%s' is unsupported in config v1; use resistor, "
          "capacitor, inductor, voltage_source or current_source.",
          i, element);
      return false;
    }
    size_t pins_token = copper_json_object_get(&doc, entry, "pins");
    if (pins_token == COPPER_JSON_NO_TOKEN ||
        doc.tokens[pins_token].type != COPPER_JSON_ARRAY ||
        doc.tokens[pins_token].child_count < 2u ||
        doc.tokens[pins_token].child_count > CLI_WORKFLOW_MAX_MODEL_PINS) {
      (void)snprintf(
          error_text, error_capacity,
          "models[%zu].pins must list 2 to 4 ordered symbol pin numbers.", i);
      return false;
    }
    CopperDesignPipelineModelTemplate *model = &out->models[i];
    model->reference = reference;
    model->model_id = model_id;
    model->element.kind = kind;
    model->use_intent_value = true;
    model->pin_count = doc.tokens[pins_token].child_count;
    for (size_t pi = 0u; pi < model->pin_count; ++pi) {
      size_t pin_token = copper_json_array_at(&doc, pins_token, pi);
      if (!copper_json_token_string(&doc, pin_token, arena,
                                    &model->pin_numbers[pi]) ||
          !model->pin_numbers[pi] || !model->pin_numbers[pi][0]) {
        (void)snprintf(error_text, error_capacity,
                       "models[%zu].pins[%zu] must be a non-empty string.", i,
                       pi);
        return false;
      }
    }
  }
  return true;
}

static bool open_project_state(const char *project_dir, Arena *arena,
                               CopperProject *project,
                               CopperDesignState *state) {
  CopperProjectError project_error;
  CopperDesignStateError state_error;
  memset(&project_error, 0, sizeof(project_error));
  memset(&state_error, 0, sizeof(state_error));
  CopperProjectStatus ps =
      copper_project_open(arena, project_dir, project, &project_error);
  if (ps != COPPER_PROJECT_OK) {
    fprintf(stderr, "ERROR: project open failed: %s (%s)\n",
            copper_project_status_name(ps),
            project_error.message ? project_error.message
                                  : copper_project_status_message(ps));
    return false;
  }
  CopperDesignStateStatus ds =
      copper_design_state_open(state, project, true, &state_error);
  if (ds != COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: design state open failed: %s (%s)\n",
            copper_design_state_status_name(ds), state_error.message);
    return false;
  }
  if (!copper_design_state_design_name(state) ||
      !copper_design_state_design_name(state)[0])
    (void)copper_design_state_set_design_name(state, project->name, NULL);
  return true;
}

static CopperDesignStateSnapshot
active_snapshot(const CopperDesignState *state) {
  return copper_design_state_has_candidate(state)
             ? COPPER_DESIGN_STATE_CANDIDATE
             : COPPER_DESIGN_STATE_COMMITTED;
}

static bool register_artifact(CopperDesignState *state, const char *key,
                              CopperArtifactType type, const char *path,
                              CopperArtifactStatus status,
                              const char *const *deps, size_t dep_count) {
  CopperArtifactSpec spec;
  CopperDesignStateError error;
  memset(&spec, 0, sizeof(spec));
  memset(&error, 0, sizeof(error));
  spec.key = key;
  spec.type = type;
  spec.path = path;
  spec.status = status;
  spec.dependencies = deps;
  spec.dependency_count = dep_count;
  CopperDesignStateStatus result =
      copper_design_state_register_artifact(state, &spec, &error);
  if (result != COPPER_DESIGN_STATE_OK)
    fprintf(stderr, "ERROR: registering artifact '%s': %s\n", key,
            error.message);
  return result == COPPER_DESIGN_STATE_OK;
}

static bool set_stage(CopperDesignState *state, CopperPipelineStage stage,
                      CopperPipelineStatus status, const char *summary,
                      const char *artifact_key) {
  CopperPipelineStageSpec spec;
  CopperDesignStateError error;
  memset(&spec, 0, sizeof(spec));
  memset(&error, 0, sizeof(error));
  spec.stage = stage;
  spec.status = status;
  spec.summary = summary;
  spec.input_artifact_keys = artifact_key ? &artifact_key : NULL;
  spec.input_artifact_count = artifact_key ? 1u : 0u;
  CopperDesignStateStatus result =
      copper_design_state_set_pipeline_stage(state, &spec, &error);
  if (result != COPPER_DESIGN_STATE_OK)
    fprintf(stderr, "WARNING: stage '%s' not recorded: %s\n",
            copper_pipeline_stage_name(stage), error.message);
  return result == COPPER_DESIGN_STATE_OK;
}

static bool append_cli_csv_catalogues(
    Arena *arena, const char *project_root, CliBuildConfig *config,
    const char *const *csv_paths, size_t csv_count, char delimiter,
    const char *const *maps, size_t map_count, char *error_text,
    size_t error_capacity) {
  if (csv_count == 0u)
    return true;
  if (csv_paths == NULL || config == NULL ||
      config->catalogue_count + csv_count > CLI_WORKFLOW_MAX_CATALOGUES) {
    (void)snprintf(error_text, error_capacity,
                   "At most %u total build catalogues are supported, including command-line CSV inputs.",
                   (unsigned)CLI_WORKFLOW_MAX_CATALOGUES);
    return false;
  }

  size_t old_count = config->catalogue_count;
  size_t new_count = old_count + csv_count;
  PartCatalogue *catalogues = (PartCatalogue *)arena_alloc_array(
      arena, sizeof(*catalogues), new_count);
  DesignCatalogueView *views = (DesignCatalogueView *)arena_alloc_array(
      arena, sizeof(*views), new_count);
  if (catalogues == NULL || views == NULL) {
    (void)snprintf(error_text, error_capacity,
                   "Out of memory adding command-line CSV catalogues.");
    return false;
  }
  if (old_count != 0u) {
    memcpy(catalogues, config->catalogues,
           sizeof(*catalogues) * old_count);
    memcpy(views, config->catalogue_views, sizeof(*views) * old_count);
    for (size_t i = 0u; i < old_count; ++i)
      views[i].catalogue = &catalogues[i];
  }
  memset(catalogues + old_count, 0,
         sizeof(*catalogues) * csv_count);
  memset(views + old_count, 0, sizeof(*views) * csv_count);

  for (size_t i = 0u; i < csv_count; ++i) {
    char resolved_path[FS_PATH_MAX];
    if (fs_file_exists(csv_paths[i])) {
      if (fs_path_absolute(resolved_path, sizeof(resolved_path),
                           csv_paths[i]) != FS_OK) {
        (void)snprintf(error_text, error_capacity,
                       "Could not resolve CSV catalogue path: %s", csv_paths[i]);
        return false;
      }
    } else if (!path_from_project(project_root, csv_paths[i], resolved_path,
                                  sizeof(resolved_path))) {
      (void)snprintf(error_text, error_capacity,
                     "CSV catalogue path does not exist: %s", csv_paths[i]);
      return false;
    }
    if (!path_has_csv_extension(resolved_path)) {
      (void)snprintf(error_text, error_capacity,
                     "--catalogue-csv requires a .csv file: %.220s", resolved_path);
      return false;
    }

    char cache_path[FS_PATH_MAX];
    char cache_digest[FS_SHA256_HEX_SIZE];
    if (!catalogue_csv_cache_path(project_root, resolved_path, delimiter,
                                  maps, map_count, cache_path, cache_digest)) {
      (void)snprintf(error_text, error_capacity,
                     "Could not prepare cache for CSV catalogue: %.220s", resolved_path);
      return false;
    }
    if (!fs_file_exists(cache_path)) {
      size_t rows = 0u;
      const char *import_message = NULL;
      if (!copper_catalogue_csv_import(resolved_path, cache_path, delimiter,
                                       maps, map_count, &rows,
                                       &import_message)) {
        (void)snprintf(error_text, error_capacity,
                       "CSV catalogue '%.150s' could not be normalized: %.220s.",
                       resolved_path,
                       import_message ? import_message : "import failed");
        return false;
      }
      printf("CSV catalogue inferred: %s (%zu part records; metadata remains unverified; cache %.12s)\n",
             resolved_path, rows, cache_digest);
    } else {
      printf("CSV catalogue cache reused: %s (cache %.12s)\n",
             resolved_path, cache_digest);
    }

    PartCatalogueError parse_error;
    size_t slot = old_count + i;
    if (part_catalogue_parse_file(arena, cache_path, &catalogues[slot],
                                  &parse_error) != PART_CATALOGUE_OK) {
      (void)snprintf(error_text, error_capacity,
                     "Normalized CSV catalogue '%.150s' failed validation: %.220s.",
                     resolved_path,
                     parse_error.message ? parse_error.message : "parse error");
      return false;
    }
    views[slot].catalogue = &catalogues[slot];
    views[slot].source = DESIGN_CATALOGUE_USER;
    views[slot].name = "command-line-csv";
    views[slot].priority = design_catalogue_default_priority(DESIGN_CATALOGUE_USER);
  }

  config->catalogues = catalogues;
  config->catalogue_views = views;
  config->catalogue_count = new_count;
  return true;
}

int copper_cli_build_command(int argc, char **argv) {
  const char *project_arg = NULL;
  const char *config_arg = NULL;
  const char *r3_override = NULL;
  const char *csv_paths[CLI_WORKFLOW_MAX_CATALOGUES];
  const char *csv_maps[64];
  size_t csv_count = 0u;
  size_t csv_map_count = 0u;
  char csv_delimiter = ',';
  bool csv_delimiter_set = false;
  for (int i = 2; i < argc; ++i) {
    if (strcmp(argv[i], "--catalogue-csv") == 0) {
      if (i + 1 >= argc || argv[i + 1][0] == '-' ||
          csv_count >= CLI_WORKFLOW_MAX_CATALOGUES) {
        fprintf(stderr, "ERROR: --catalogue-csv requires a path; at most %u CSV inputs are allowed.\n",
                (unsigned)CLI_WORKFLOW_MAX_CATALOGUES);
        return 64;
      }
      csv_paths[csv_count++] = argv[++i];
      continue;
    }
    if (strcmp(argv[i], "--csv-delimiter") == 0) {
      if (i + 1 >= argc || argv[i + 1][0] == '-') {
        fprintf(stderr, "ERROR: --csv-delimiter requires comma, semicolon or tab.\n");
        return 64;
      }
      const char *value = argv[++i];
      csv_delimiter_set = true;
      if (strcmp(value, "comma") == 0) csv_delimiter = ',';
      else if (strcmp(value, "semicolon") == 0) csv_delimiter = ';';
      else if (strcmp(value, "tab") == 0) csv_delimiter = '\t';
      else {
        fprintf(stderr, "ERROR: unsupported CSV delimiter '%s'.\n", value);
        return 64;
      }
      continue;
    }
    if (strcmp(argv[i], "--csv-map") == 0) {
      if (i + 1 >= argc || argv[i + 1][0] == '-' || csv_map_count >= 64u ||
          strchr(argv[i + 1], '=') == NULL || strlen(argv[i + 1]) > 256u) {
        fprintf(stderr, "ERROR: --csv-map requires field=header (max 64 mappings, 256 characters each).\n");
        return 64;
      }
      csv_maps[csv_map_count++] = argv[++i];
      continue;
    }
    if (strcmp(argv[i], "--project") == 0 || strcmp(argv[i], "--config") == 0) {
      bool is_project = strcmp(argv[i], "--project") == 0;
      const char **destination = is_project ? &project_arg : &config_arg;
      if (i + 1 >= argc || argv[i + 1][0] == '-' || *destination != NULL) {
        fprintf(stderr,
                "ERROR: %s requires one path and may be supplied once.\n",
                argv[i]);
        return 64;
      }
      *destination = argv[++i];
      continue;
    }
    if (argv[i][0] == '-') {
      fprintf(stderr, "ERROR: unknown build option '%s'.\n", argv[i]);
      return 64;
    }
    if (r3_override != NULL) {
      fprintf(stderr, "ERROR: only one R3 intent path may be supplied.\n");
      return 64;
    }
    r3_override = argv[i];
  }
  if (csv_count == 0u && (csv_map_count != 0u || csv_delimiter_set)) {
    fprintf(stderr, "ERROR: --csv-map and --csv-delimiter require --catalogue-csv.\n");
    return 64;
  }
  const char *project_dir = project_arg ? project_arg : ".";
  Arena arena;
  arena_init(&arena, 262144u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!open_project_state(project_dir, &arena, &project, &state)) {
    arena_destroy(&arena);
    return 1;
  }

  char config_default[FS_PATH_MAX];
  char config_path[FS_PATH_MAX];
  if (!config_arg) {
    if (fs_path_join(config_default, sizeof(config_default), project.copper_dir,
                     "build.json") != FS_OK) {
      fprintf(stderr, "ERROR: build config path exceeds path limit.\n");
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 1;
    }
    config_arg = config_default;
  }
  if (!path_from_project(project.root_dir, config_arg, config_path,
                         sizeof(config_path))) {
    fprintf(stderr,
            "ERROR: build config not found: %s\n"
            "Create/edit .copper/build.json. `copper new` creates a schema-v1 "
            "template.\n",
            config_arg);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }
  const unsigned char *config_bytes = NULL;
  size_t config_length = 0u;
  if (fs_read_file_arena(&arena, config_path, &config_bytes, &config_length) !=
      FS_OK) {
    fprintf(stderr, "ERROR: cannot read build config: %s\n", config_path);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }
  CliBuildConfig config;
  char config_error[512] = {0};
  if (!parse_build_config(&arena, (const char *)config_bytes, config_length,
                          project.root_dir, &config, config_error,
                          sizeof(config_error))) {
    fprintf(stderr, "ERROR: invalid build config: %s\n", config_error);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }
  if (!append_cli_csv_catalogues(&arena, project.root_dir, &config,
                                 csv_paths, csv_count, csv_delimiter,
                                 csv_maps, csv_map_count, config_error,
                                 sizeof(config_error))) {
    fprintf(stderr, "ERROR: command-line CSV catalogue: %s\n", config_error);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }
  const char *r3_configured = r3_override ? r3_override : config.r3_path;
  char r3_path[FS_PATH_MAX];
  if (!path_from_project(project.root_dir, r3_configured, r3_path,
                         sizeof(r3_path))) {
    fprintf(stderr, "ERROR: R3 intent not found: %s\n", r3_configured);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }
  const unsigned char *r3_bytes = NULL;
  size_t r3_length = 0u;
  if (fs_read_file_arena(&arena, r3_path, &r3_bytes, &r3_length) != FS_OK ||
      r3_length == 0u) {
    fprintf(stderr, "ERROR: could not read non-empty R3 intent: %s\n", r3_path);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }

  CopperR3Intent intent;
  CopperR3Error r3_error;
  memset(&r3_error, 0, sizeof(r3_error));
  CopperR3Status r3_status = copper_r3_parse(&arena, (const char *)r3_bytes,
                                             r3_length, &intent, &r3_error);
  if (r3_status != COPPER_R3_OK) {
    fprintf(stderr, "ERROR: R3 parse failed: %s field=%s item=%zu\n",
            copper_r3_status_name(r3_status),
            r3_error.field ? r3_error.field : "-", r3_error.item_index);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }

  uint64_t candidate_revision = copper_design_state_candidate_revision(&state);
  if (!copper_design_state_has_candidate(&state)) {
    CopperDesignStateError state_error;
    CopperDesignStateStatus state_status = copper_design_state_create_candidate(
        &state, &candidate_revision, &state_error);
    if (state_status != COPPER_DESIGN_STATE_OK) {
      fprintf(stderr, "ERROR: cannot create build candidate: %s\n",
              state_error.message);
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 1;
    }
  }

  CopperR3Error replay_error;
  memset(&replay_error, 0, sizeof(replay_error));
  r3_status = copper_r3_replay_design_state_events(
      &intent, &state, COPPER_DESIGN_STATE_CANDIDATE, &replay_error);
  if (r3_status != COPPER_R3_OK) {
    fprintf(stderr, "ERROR: cannot replay trusted R3 decisions: %s\n",
            replay_error.message ? replay_error.message
                                 : copper_r3_status_name(r3_status));
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }
  CopperR3Readiness readiness = copper_r3_readiness(&intent);
  if (readiness != COPPER_R3_READY) {
    fprintf(stderr,
            "BLOCKED: R3 readiness is %s. Resolve blocking clarifications and "
            "required assumptions before build.\n",
            copper_r3_readiness_name(readiness));
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }

  KicadAssetRootOptions root_options;
  KicadAssetRoots roots;
  memset(&root_options, 0, sizeof(root_options));
  memset(&roots, 0, sizeof(roots));
  if (config.symbol_root != NULL) {
    root_options.symbol_root =
        directory_from_project(&arena, project.root_dir, config.symbol_root);
    if (root_options.symbol_root == NULL) {
      fprintf(stderr,
              "ERROR: configured assets.symbol_root does not exist relative to "
              "project: %s\n",
              config.symbol_root);
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 2;
    }
  }
  if (config.footprint_root != NULL) {
    root_options.footprint_root =
        directory_from_project(&arena, project.root_dir, config.footprint_root);
    if (root_options.footprint_root == NULL) {
      fprintf(stderr,
              "ERROR: configured assets.footprint_root does not exist relative "
              "to project: %s\n",
              config.footprint_root);
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 2;
    }
  }
  if (config.copper_asset_root != NULL) {
    root_options.copper_asset_root = directory_from_project(
        &arena, project.root_dir, config.copper_asset_root);
    if (root_options.copper_asset_root == NULL) {
      fprintf(stderr,
              "ERROR: configured assets.copper_asset_root does not exist "
              "relative to project: %s\n",
              config.copper_asset_root);
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 2;
    }
  }
  root_options.project_directory = project.root_dir;
  root_options.symbol_table_path =
      project.has_symbol_table ? project.symbol_table_file : NULL;
  root_options.footprint_table_path =
      project.has_footprint_table ? project.footprint_table_file : NULL;
  KicadAssetDiscoveryStatus discovery =
      kicad_asset_roots_discover(&arena, &root_options, &roots);
  if (discovery != KICAD_DISCOVERY_OK || !roots.symbols_available ||
      !roots.footprints_available) {
    fprintf(stderr,
            "BLOCKED: local KiCad asset roots are incomplete (discovery=%s, "
            "symbols=%s, footprints=%s). Configure assets.symbol_root and "
            "assets.footprint_root or valid project library tables.\n",
            kicad_asset_discovery_status_name(discovery),
            roots.symbols_available ? "available" : "missing",
            roots.footprints_available ? "available" : "missing");
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }

  CopperNetlistVerifyOptions netlist_options =
      copper_netlist_verify_default_options();
  CopperDesignPipelineOptions pipeline_options;
  memset(&pipeline_options, 0, sizeof(pipeline_options));
  pipeline_options.catalogues = config.catalogue_views;
  pipeline_options.catalogue_count = config.catalogue_count;
  pipeline_options.intent_source_path = r3_path;
  pipeline_options.asset_roots = &roots;
  pipeline_options.check_kicad_assets = true;
  pipeline_options.require_symbol = true;
  pipeline_options.require_footprint = true;
  pipeline_options.require_verified_identity = config.require_verified_identity;
  pipeline_options.verify_netlist = true;
  pipeline_options.require_netlist_verification = true;
  pipeline_options.netlist_verify_options = &netlist_options;
  pipeline_options.model_templates = config.models;
  pipeline_options.model_template_count = config.model_count;
  pipeline_options.design_state = &state;

  CopperR3PipelineResult pipeline_result;
  memset(&pipeline_result, 0, sizeof(pipeline_result));
  r3_status = copper_r3_pipeline_run(&arena, &intent, &pipeline_options,
                                     &pipeline_result);
  if (r3_status != COPPER_R3_OK || !pipeline_result.pipeline_executed ||
      (pipeline_result.pipeline_status != COPPER_DESIGN_PIPELINE_OK &&
       pipeline_result.pipeline_status != COPPER_DESIGN_PIPELINE_PARTIAL)) {
    size_t report_length = 0u;
    char *pipeline_text = copper_design_pipeline_report_to_text(
        &arena, &pipeline_result.pipeline, &report_length);
    fprintf(
        stderr, "BLOCKED: R3 pipeline status=%s, design pipeline=%s.\n",
        copper_r3_status_name(r3_status),
        copper_design_pipeline_status_name(pipeline_result.pipeline_status));
    if (pipeline_text && report_length)
      fputs(pipeline_text, stderr);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }
  /* Do not let a partial catalogue/pin resolution masquerade as an MNA
   * failure or proceed to R4 with an empty topology. Emit the resolver's
   * component-level findings before any candidate output directory is made. */
  if (!pipeline_result.pipeline.resolution_complete ||
      !pipeline_result.pipeline.topology_available ||
      !pipeline_result.pipeline.topology_complete ||
      !pipeline_result.pipeline.bindings_complete) {
    size_t report_length = 0u;
    char *pipeline_text = copper_design_pipeline_report_to_text(
        &arena, &pipeline_result.pipeline, &report_length);
    fprintf(stderr,
            "BLOCKED: design resolution/topology/bindings are incomplete; "
            "R4 output was not created.\n");
    if (pipeline_text && report_length)
      fputs(pipeline_text, stderr);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }

  printf("R3: READY | requirements=%zu constraints=%zu PASS=%zu FAIL=%zu "
         "UNVERIFIED=%zu\n",
         pipeline_result.requirement_count, pipeline_result.constraint_count,
         pipeline_result.pass_count, pipeline_result.fail_count,
         pipeline_result.unverified_count);
  printf("MNA: %s | components=%zu nets=%zu bindings=%zu\n",
         pipeline_result.pipeline.engineering.simulation_converged
             ? "CONVERGED"
             : "NOT_CONVERGED",
         pipeline_result.pipeline.intent
             ? pipeline_result.pipeline.intent->component_count
             : 0u,
         pipeline_result.pipeline.topology.net_count,
         pipeline_result.pipeline.binding_count);
  if (pipeline_result.fail_count != 0u) {
    fprintf(stderr, "BLOCKED: R3 evaluation contains %zu FAIL findings.\n",
            pipeline_result.fail_count);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }

  char candidate_parent[FS_PATH_MAX];
  char run_parent[FS_PATH_MAX];
  char run_name[64];
  if (fs_path_join(candidate_parent, sizeof(candidate_parent),
                   project.derived_dir, "r4_candidates") != FS_OK ||
      fs_create_directories(candidate_parent) != FS_OK) {
    fprintf(stderr, "ERROR: cannot create R4 candidate parent directory.\n");
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }
  (void)snprintf(run_name, sizeof(run_name), "R%06" PRIu64, candidate_revision);
  if (fs_path_join(run_parent, sizeof(run_parent), candidate_parent,
                   run_name) != FS_OK ||
      fs_create_directory(run_parent) != FS_OK) {
    fprintf(stderr,
            "ERROR: cannot create R4 output folder for candidate R%06" PRIu64
            ". Reject the old candidate or create a new candidate before "
            "rebuilding.\n",
            candidate_revision);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }

  CopperR3KicadAdapterOptions adapter_options;
  memset(&adapter_options, 0, sizeof(adapter_options));
  adapter_options.output_parent = run_parent;
  adapter_options.symbol_root = roots.symbol_root;
  adapter_options.footprint_root = roots.footprint_root;
  adapter_options.board_width_nm = config.board_width_nm;
  adapter_options.board_height_nm = config.board_height_nm;
  adapter_options.maximum_components = config.maximum_components;
  adapter_options.source_r3_json = (const char *)r3_bytes;
  adapter_options.source_r3_json_length = r3_length;
  adapter_options.jlc_catalogues = config.jlc_catalogue_views;
  adapter_options.jlc_catalogue_count = config.supplier_catalogue_count;
  CopperR3KicadAdapterResult adapter_result;
  CopperR3KicadAdapterStatus adapter_status = copper_r3_kicad_adapter_compile(
      &arena, &intent, &pipeline_result, &adapter_options, &adapter_result);
  if (adapter_status != COPPER_R3_KICAD_ADAPTER_OK &&
      adapter_status != COPPER_R3_KICAD_ADAPTER_PARTIAL) {
    fprintf(stderr,
            "ERROR: typed R3-to-R4 adapter rejected candidate: %s (%s)\n",
            copper_r3_kicad_adapter_status_name(adapter_status),
            adapter_result.message ? adapter_result.message : "no diagnostic");
    /* run_parent was created exclusively for this uncommitted candidate. If
     * the adapter rejects before producing a valid project, remove the empty
     * staging directory so the same candidate revision can be retried. */
    (void)fs_remove_tree(run_parent);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }

  char compiler_intent_path[FS_PATH_MAX];
  char candidate_copper_dir[FS_PATH_MAX];
  char engineering_result_path[FS_PATH_MAX];
  if (fs_path_join(candidate_copper_dir, sizeof(candidate_copper_dir),
                   adapter_result.compiler.project_directory,
                   ".copper") != FS_OK ||
      fs_path_join(compiler_intent_path, sizeof(compiler_intent_path),
                   candidate_copper_dir, "intent.json") != FS_OK ||
      fs_path_join(engineering_result_path, sizeof(engineering_result_path),
                   candidate_copper_dir, "engineering_result.json") != FS_OK ||
      engineering_loop_json_write_file(&pipeline_result.pipeline.topology,
                                       &pipeline_result.pipeline.engineering,
                                       engineering_result_path) != FS_OK) {
    fprintf(stderr, "ERROR: native candidate exists, but detailed engineering "
                    "result could not be persisted.\n");
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }

  const char *source_dependencies[] = {"pipeline.intent"};
  const char *compiler_intent_dependencies[] = {
      "r4.source_r3", "pipeline.resolution", "pipeline.topology"};
  const char *engineering_dependencies[] = {"pipeline.topology",
                                            "pipeline.circuit", "pipeline.mna"};
  const char *adapter_dependencies[] = {"r4.source_r3", "r4.compiler_intent",
                                        "pipeline.engineering_result"};
  const char *generated_dependencies[] = {"r4.compiler_intent"};
  if (!register_artifact(&state, "r4.source_r3", COPPER_ARTIFACT_INTENT,
                         adapter_result.source_r3_path, COPPER_ARTIFACT_PASS,
                         source_dependencies, 1u) ||
      !register_artifact(&state, "r4.compiler_intent", COPPER_ARTIFACT_INTENT,
                         compiler_intent_path, COPPER_ARTIFACT_PASS,
                         compiler_intent_dependencies, 3u) ||
      !register_artifact(
          &state, "pipeline.engineering_result", COPPER_ARTIFACT_MNA_RESULT,
          engineering_result_path,
          pipeline_result.pipeline.engineering.simulation_converged
              ? COPPER_ARTIFACT_PASS
              : COPPER_ARTIFACT_UNVERIFIED,
          engineering_dependencies, 3u) ||
      !register_artifact(&state, "r4.adapter_report", COPPER_ARTIFACT_REPORT,
                         adapter_result.adapter_report_path,
                         adapter_status == COPPER_R3_KICAD_ADAPTER_OK
                             ? COPPER_ARTIFACT_PASS
                             : COPPER_ARTIFACT_UNVERIFIED,
                         adapter_dependencies, 3u) ||
      !register_artifact(&state, "r4.schematic", COPPER_ARTIFACT_SCHEMATIC,
                         adapter_result.compiler.schematic_path,
                         COPPER_ARTIFACT_PASS, generated_dependencies, 1u) ||
      !register_artifact(&state, "r4.board", COPPER_ARTIFACT_PCB,
                         adapter_result.compiler.board_path,
                         COPPER_ARTIFACT_PASS, generated_dependencies, 1u) ||
      !register_artifact(&state, "r4.project", COPPER_ARTIFACT_OTHER,
                         adapter_result.compiler.project_file_path,
                         COPPER_ARTIFACT_PASS, generated_dependencies, 1u) ||
      !register_artifact(&state, "r4.generation_manifest",
                         COPPER_ARTIFACT_REPORT,
                         adapter_result.compiler.manifest_path,
                         COPPER_ARTIFACT_PASS, generated_dependencies, 1u)) {
    fprintf(stderr, "ERROR: native output succeeded but Design State artifact "
                    "capture failed.\n");
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }
  (void)set_stage(&state, COPPER_STAGE_SCHEMATIC_GENERATION,
                  COPPER_PIPELINE_PASS,
                  "Native schematic generated and re-read by Copper compiler.",
                  "r4.schematic");
  (void)set_stage(&state, COPPER_STAGE_NETLIST_PARITY,
                  COPPER_PIPELINE_UNVERIFIED,
                  "Copper internal projection/read-back completed; external "
                  "KiCad schematic/PCB parity oracle has not run.",
                  "r4.adapter_report");
  (void)set_stage(
      &state, COPPER_STAGE_PCB_GENERATION, COPPER_PIPELINE_UNVERIFIED,
      "Native PCB file generated and internally re-read; routing, physical "
      "connectivity, and full KiCad DRC are not established.",
      "r4.board");
  (void)set_stage(&state, COPPER_STAGE_INITIAL_PHYSICS, COPPER_PIPELINE_SKIPPED,
                  "Initial PCB is unrouted; physical network analysis is not "
                  "applicable at this milestone.",
                  NULL);
  (void)set_stage(&state, COPPER_STAGE_DFM_ROUTING, COPPER_PIPELINE_SKIPPED,
                  "Placement legalization and routing are not invoked by this "
                  "compiler-v1 build.",
                  NULL);
  (void)set_stage(&state, COPPER_STAGE_POST_DFM_PHYSICS,
                  COPPER_PIPELINE_SKIPPED, "Post-routing physics has not run.",
                  NULL);
  (void)set_stage(&state, COPPER_STAGE_POST_LAYOUT_MNA, COPPER_PIPELINE_SKIPPED,
                  "Post-layout extraction and MNA have not run.", NULL);
  (void)set_stage(
      &state, COPPER_STAGE_KICAD_DRC, COPPER_PIPELINE_UNVERIFIED,
      "External KiCad ERC/DRC/parity has not been invoked by copper build.",
      "r4.generation_manifest");

  CopperDesignEventSpec event;
  CopperDesignStateError state_error;
  memset(&event, 0, sizeof(event));
  memset(&state_error, 0, sizeof(state_error));
  event.action = "build.r3_to_r4";
  event.actor = "copper";
  event.target = adapter_result.compiler.project_name;
  event.message = adapter_result.message;
  (void)copper_design_state_record_event(&state, &event, &state_error);

  char report_name[96], report_path[FS_PATH_MAX];
  (void)snprintf(report_name, sizeof(report_name),
                 "build_candidate_R%06" PRIu64 ".txt", candidate_revision);
  if (fs_path_join(report_path, sizeof(report_path), project.reports_dir,
                   report_name) == FS_OK) {
    CopperDesignStateStatus write_status = copper_design_state_write_report(
        &state, COPPER_DESIGN_STATE_CANDIDATE, report_path, &state_error);
    if (write_status == COPPER_DESIGN_STATE_OK)
      printf("Design State report: %s\n", report_path);
    else
      fprintf(stderr, "WARNING: state report could not be written: %s\n",
              state_error.message);
  }
  printf("R4 adapter: %s | %s\n",
         copper_r3_kicad_adapter_status_name(adapter_status),
         adapter_result.message ? adapter_result.message : "");
  if (adapter_result.supplier_catalogue_count != 0u) {
    printf("JLCPCB offline sourcing: matched=%zu unsourced=%zu stale=%zu "
           "identity_conflicts=%zu\n",
           adapter_result.supplier_matched_count,
           adapter_result.supplier_unsourced_count,
           adapter_result.supplier_stale_count,
           adapter_result.supplier_identity_conflict_count);
  }
  printf("Candidate: R%06" PRIu64 " | generated project: %s\n",
         candidate_revision, adapter_result.compiler.project_directory);
  printf("Schematic: %s\nPCB: %s\nAdapter report: %s\n",
         adapter_result.compiler.schematic_path,
         adapter_result.compiler.board_path,
         adapter_result.adapter_report_path);
  puts("Candidate remains uncommitted. This is not a routing, DRC, or "
       "manufacturing-ready result.");
  copper_design_state_close(&state);
  arena_destroy(&arena);
  return 0;
}

static bool topic_matches(const char *topic, const char *name) {
  return topic == NULL || strcmp(topic, "all") == 0 || strcmp(topic, name) == 0;
}

static void print_artifacts(const CopperDesignState *state,
                            CopperDesignStateSnapshot snapshot,
                            const char *topic) {
  size_t count = copper_design_state_artifact_count(state, snapshot);
  for (size_t i = 0u; i < count; ++i) {
    CopperArtifactView view;
    CopperDesignStateError error;
    memset(&error, 0, sizeof(error));
    if (copper_design_state_artifact_at(state, snapshot, i, &view, &error) !=
        COPPER_DESIGN_STATE_OK)
      continue;
    bool show = topic_matches(topic, "all");
    if (topic_matches(topic, "parts") &&
        (view.type == COPPER_ARTIFACT_CATALOGUE ||
         view.type == COPPER_ARTIFACT_RESOLUTION ||
         strcmp(view.key, "pipeline.engineering_result") == 0))
      show = true;
    if (topic_matches(topic, "topology") &&
        (view.type == COPPER_ARTIFACT_TOPOLOGY ||
         strcmp(view.key, "pipeline.engineering_result") == 0))
      show = true;
    if (topic_matches(topic, "circuit") &&
        (view.type == COPPER_ARTIFACT_CIRCUIT ||
         strcmp(view.key, "pipeline.engineering_result") == 0))
      show = true;
    if (topic_matches(topic, "mna") && view.type == COPPER_ARTIFACT_MNA_RESULT)
      show = true;
    if (topic_matches(topic, "board") &&
        (view.type == COPPER_ARTIFACT_SCHEMATIC ||
         view.type == COPPER_ARTIFACT_NETLIST ||
         view.type == COPPER_ARTIFACT_PCB))
      show = true;
    if (show) {
      printf("ARTIFACT %-26s %-16s %-13s file=%s", view.key,
             copper_artifact_type_name(view.type),
             copper_artifact_status_name(view.status),
             copper_artifact_file_state_name(view.file_state));
      if (view.path)
        printf(" path=%s", view.path);
      putchar('\n');
    }
  }
}

static void print_evidence(const CopperDesignState *state,
                           CopperDesignStateSnapshot snapshot,
                           const char *topic) {
  size_t count = copper_design_state_evidence_count(state, snapshot);
  for (size_t i = 0u; i < count; ++i) {
    CopperEvidenceView view;
    CopperDesignStateError error;
    memset(&error, 0, sizeof(error));
    if (copper_design_state_evidence_at(state, snapshot, i, &view, &error) !=
        COPPER_DESIGN_STATE_OK)
      continue;
    bool show = topic_matches(topic, "all");
    if (topic_matches(topic, "connectivity") &&
        view.category == COPPER_EVIDENCE_CONNECTIVITY)
      show = true;
    if (topic_matches(topic, "dfm") && view.category == COPPER_EVIDENCE_DFM)
      show = true;
    if (topic_matches(topic, "physics") &&
        view.category == COPPER_EVIDENCE_PHYSICS)
      show = true;
    if (topic_matches(topic, "mna") &&
        view.category == COPPER_EVIDENCE_ELECTRICAL)
      show = true;
    if (topic_matches(topic, "parts") &&
        view.category == COPPER_EVIDENCE_RESOLUTION)
      show = true;
    if (topic_matches(topic, "topology") &&
        view.category == COPPER_EVIDENCE_TOPOLOGY)
      show = true;
    if (topic_matches(topic, "circuit") &&
        view.category == COPPER_EVIDENCE_ELECTRICAL)
      show = true;
    if (show) {
      printf("EVIDENCE %-32s %-11s severity=%s", view.key,
             copper_evidence_verdict_name(view.verdict),
             copper_evidence_severity_name(view.severity));
      if (view.subject)
        printf(" subject=%s", view.subject);
      if (view.metric)
        printf(" metric=%s", view.metric);
      if (view.has_actual)
        printf(" actual=%.17g %s", view.actual, view.unit ? view.unit : "");
      putchar('\n');
      if (view.message)
        printf("  %s\n", view.message);
    }
  }
}

static size_t json_field_token(const CopperJsonDocument *doc,
                               size_t object_token, const char *field) {
  if (!doc || object_token == COPPER_JSON_NO_TOKEN ||
      doc->tokens[object_token].type != COPPER_JSON_OBJECT)
    return COPPER_JSON_NO_TOKEN;
  return copper_json_object_get(doc, object_token, field);
}

static const char *json_string_field(const CopperJsonDocument *doc,
                                     size_t object_token, const char *field,
                                     Arena *arena) {
  size_t token = json_field_token(doc, object_token, field);
  const char *value = NULL;
  if (token == COPPER_JSON_NO_TOKEN ||
      doc->tokens[token].type != COPPER_JSON_STRING ||
      !copper_json_token_string(doc, token, arena, &value))
    return NULL;
  return value;
}

static const char *json_string_or(const CopperJsonDocument *doc,
                                  size_t object_token, const char *field,
                                  Arena *arena) {
  const char *value = json_string_field(doc, object_token, field, arena);
  return value != NULL && value[0] != '\0' ? value : "-";
}

static void print_json_value(const CopperJsonDocument *doc, size_t token,
                             Arena *arena) {
  if (!doc || token == COPPER_JSON_NO_TOKEN) {
    fputs("null", stdout);
    return;
  }
  const CopperJsonToken *value = &doc->tokens[token];
  if (value->type == COPPER_JSON_STRING) {
    const char *string = NULL;
    if (copper_json_token_string(doc, token, arena, &string) && string)
      printf("%s", string);
    else
      fputs("<invalid-string>", stdout);
  } else if (value->type == COPPER_JSON_NULL) {
    fputs("null", stdout);
  } else if (value->end >= value->start &&
             value->end - value->start <= (size_t)INT_MAX) {
    printf("%.*s", (int)(value->end - value->start),
           doc->source + value->start);
  } else {
    fputs("<invalid-value>", stdout);
  }
}

static bool load_engineering_result(const CopperDesignState *state,
                                    CopperDesignStateSnapshot snapshot,
                                    Arena *arena, CopperJsonDocument *doc,
                                    const char **path_out) {
  CopperArtifactView artifact;
  CopperDesignStateError state_error;
  CopperJsonError json_error;
  const unsigned char *bytes = NULL;
  size_t length = 0u;
  memset(&state_error, 0, sizeof(state_error));
  if (copper_design_state_get_artifact(
          state, snapshot, "pipeline.engineering_result", &artifact,
          &state_error) != COPPER_DESIGN_STATE_OK ||
      artifact.path == NULL ||
      fs_read_file_arena(arena, artifact.path, &bytes, &length) != FS_OK ||
      length == 0u ||
      copper_json_parse(arena, (const char *)bytes, length, doc, &json_error) !=
          COPPER_JSON_OK)
    return false;
  if (path_out)
    *path_out = artifact.path;
  return true;
}

static void print_engineering_details(const CopperDesignState *state,
                                      CopperDesignStateSnapshot snapshot,
                                      Arena *arena, const char *topic) {
  CopperJsonDocument doc;
  const char *path = NULL;
  if (!load_engineering_result(state, snapshot, arena, &doc, &path)) {
    if (strcmp(topic, "parts") == 0 || strcmp(topic, "topology") == 0 ||
        strcmp(topic, "circuit") == 0 || strcmp(topic, "mna") == 0 ||
        strcmp(topic, "all") == 0)
      puts("DETAIL: persisted engineering_result.json is unavailable for this "
           "snapshot.");
    return;
  }

  printf("ENGINEERING_RESULT: %s\n", path);
  size_t token = COPPER_JSON_NO_TOKEN;
  if (strcmp(topic, "parts") == 0 || strcmp(topic, "all") == 0) {
    token = json_field_token(&doc, doc.root, "resolved_components");
    puts("RESOLVED PARTS:");
    for (size_t i = 0u;
         token != COPPER_JSON_NO_TOKEN && i < doc.tokens[token].child_count;
         ++i) {
      size_t item = copper_json_array_at(&doc, token, i);
      bool catalogue_part_resolved = false;
      size_t catalogue_part_token =
          json_field_token(&doc, item, "catalogue_part_resolved");
      if (catalogue_part_token != COPPER_JSON_NO_TOKEN)
        (void)copper_json_token_bool(&doc, catalogue_part_token,
                                     &catalogue_part_resolved);
      const char *resolved_kind =
          catalogue_part_resolved ? json_string_or(&doc, item, "kind", arena)
                                  : "EXPLICIT_MODEL";
      printf("  %-5s part=%s kind=%s manufacturer=%s mpn=%s\n",
             json_string_or(&doc, item, "reference", arena),
             json_string_or(&doc, item, "part_id", arena), resolved_kind,
             json_string_or(&doc, item, "manufacturer", arena),
             json_string_or(&doc, item, "mpn", arena));
      printf(
          "         symbol=%s footprint=%s model=%s circuit=%s identity=%s\n",
          json_string_or(&doc, item, "symbol_id", arena),
          json_string_or(&doc, item, "footprint_id", arena),
          json_string_or(&doc, item, "model_id", arena),
          json_string_or(&doc, item, "circuit_model", arena),
          json_string_or(&doc, item, "identity_source_status", arena));
    }
  }

  if (strcmp(topic, "topology") == 0 || strcmp(topic, "all") == 0) {
    size_t topology = json_field_token(&doc, doc.root, "topology");
    size_t summary = json_field_token(&doc, topology, "summary");
    if (summary != COPPER_JSON_NO_TOKEN) {
      printf("TOPOLOGY: components=");
      print_json_value(&doc, json_field_token(&doc, summary, "components"),
                       arena);
      printf(" terminals=");
      print_json_value(&doc, json_field_token(&doc, summary, "terminals"),
                       arena);
      printf(" nets=");
      print_json_value(&doc, json_field_token(&doc, summary, "nets"), arena);
      printf(" connections=");
      print_json_value(&doc, json_field_token(&doc, summary, "connections"),
                       arena);
      putchar('\n');
    }
    size_t components = json_field_token(&doc, topology, "components");
    for (size_t i = 0u; components != COPPER_JSON_NO_TOKEN &&
                        i < doc.tokens[components].child_count;
         ++i) {
      size_t component = copper_json_array_at(&doc, components, i);
      printf("  COMPONENT %-5s value=%s part=%s\n",
             json_string_or(&doc, component, "reference", arena),
             json_string_or(&doc, component, "value", arena),
             json_string_or(&doc, component, "part_id", arena));
      size_t pins = json_field_token(&doc, component, "pins");
      for (size_t pi = 0u;
           pins != COPPER_JSON_NO_TOKEN && pi < doc.tokens[pins].child_count;
           ++pi) {
        size_t pin = copper_json_array_at(&doc, pins, pi);
        printf("    PIN %-4s net=%s state=%s pad=%s\n",
               json_string_or(&doc, pin, "number", arena),
               json_string_or(&doc, pin, "net", arena),
               json_string_or(&doc, pin, "state", arena),
               json_string_or(&doc, pin, "footprint_pad", arena));
      }
    }
    size_t nets = json_field_token(&doc, topology, "nets");
    for (size_t i = 0u;
         nets != COPPER_JSON_NO_TOKEN && i < doc.tokens[nets].child_count;
         ++i) {
      size_t net = copper_json_array_at(&doc, nets, i);
      printf("  NET %-12s class=%s purpose=%s terminals=",
             json_string_or(&doc, net, "name", arena),
             json_string_or(&doc, net, "class", arena),
             json_string_or(&doc, net, "purpose", arena));
      print_json_value(&doc, json_field_token(&doc, net, "connection_count"),
                       arena);
      putchar('\n');
    }
  }

  if (strcmp(topic, "circuit") == 0 || strcmp(topic, "all") == 0) {
    size_t circuit = json_field_token(&doc, doc.root, "circuit");
    printf("CIRCUIT: built=");
    print_json_value(&doc, json_field_token(&doc, circuit, "built"), arena);
    printf(" nodes=");
    print_json_value(&doc, json_field_token(&doc, circuit, "node_count"),
                     arena);
    putchar('\n');
    size_t elements = json_field_token(&doc, circuit, "elements");
    for (size_t i = 0u; elements != COPPER_JSON_NO_TOKEN &&
                        i < doc.tokens[elements].child_count;
         ++i) {
      size_t element = copper_json_array_at(&doc, elements, i);
      printf("  ELEMENT %-5s kind=%-16s nodes=(",
             json_string_or(&doc, element, "reference", arena),
             json_string_or(&doc, element, "kind", arena));
      print_json_value(&doc, json_field_token(&doc, element, "n1"), arena);
      putchar(',');
      print_json_value(&doc, json_field_token(&doc, element, "n2"), arena);
      putchar(',');
      print_json_value(&doc, json_field_token(&doc, element, "n3"), arena);
      putchar(',');
      print_json_value(&doc, json_field_token(&doc, element, "n4"), arena);
      printf(") value_si=");
      print_json_value(&doc, json_field_token(&doc, element, "value_si"),
                       arena);
      putchar('\n');
    }
  }

  if (strcmp(topic, "mna") == 0 || strcmp(topic, "all") == 0) {
    size_t simulation = json_field_token(&doc, doc.root, "simulation");
    printf("MNA: status=");
    print_json_value(&doc, json_field_token(&doc, simulation, "status"), arena);
    printf(" converged=");
    print_json_value(&doc, json_field_token(&doc, simulation, "converged"),
                     arena);
    printf(" iterations=");
    print_json_value(&doc, json_field_token(&doc, simulation, "iterations"),
                     arena);
    printf(" max_delta_v=");
    print_json_value(&doc, json_field_token(&doc, simulation, "max_delta_v"),
                     arena);
    printf(" scaled_residual=");
    print_json_value(
        &doc, json_field_token(&doc, simulation, "scaled_residual"), arena);
    printf(" gmin_used_s=");
    print_json_value(&doc, json_field_token(&doc, simulation, "gmin_used_s"),
                     arena);
    putchar('\n');
    size_t voltages = json_field_token(&doc, simulation, "node_voltages_v");
    for (size_t i = 0u; voltages != COPPER_JSON_NO_TOKEN &&
                        i < doc.tokens[voltages].child_count;
         ++i) {
      printf("  NODE %zu voltage_v=", i);
      print_json_value(&doc, copper_json_array_at(&doc, voltages, i), arena);
      putchar('\n');
    }
    size_t currents = json_field_token(&doc, simulation, "element_currents_a");
    size_t elements = COPPER_JSON_NO_TOKEN;
    size_t circuit = json_field_token(&doc, doc.root, "circuit");
    elements = json_field_token(&doc, circuit, "elements");
    for (size_t i = 0u; currents != COPPER_JSON_NO_TOKEN &&
                        i < doc.tokens[currents].child_count;
         ++i) {
      size_t element = elements != COPPER_JSON_NO_TOKEN &&
                               i < doc.tokens[elements].child_count
                           ? copper_json_array_at(&doc, elements, i)
                           : COPPER_JSON_NO_TOKEN;
      printf("  BRANCH %-5s current_a=",
             element != COPPER_JSON_NO_TOKEN
                 ? (json_string_or(&doc, element, "reference", arena))
                 : "-");
      print_json_value(&doc, copper_json_array_at(&doc, currents, i), arena);
      putchar('\n');
    }
  }
}

int copper_cli_debug_command(int argc, char **argv) {
  const char *topic = NULL;
  const char *project_dir = NULL;
  for (int i = 2; i < argc; ++i) {
    if (strcmp(argv[i], "--project") == 0) {
      if (i + 1 >= argc || argv[i + 1][0] == '-' || project_dir != NULL) {
        fprintf(
            stderr,
            "ERROR: --project requires one path and may be supplied once.\n");
        return 64;
      }
      project_dir = argv[++i];
      continue;
    }
    if (argv[i][0] == '-') {
      fprintf(stderr, "ERROR: unknown debug option '%s'.\n", argv[i]);
      return 64;
    }
    if (topic != NULL) {
      fprintf(stderr, "ERROR: debug accepts at most one topic.\n");
      return 64;
    }
    topic = argv[i];
  }
  static const char *const valid_topics[] = {
      "pipeline", "parts",        "topology", "circuit", "mna",
      "board",    "connectivity", "dfm",      "physics", "all"};
  if (topic != NULL) {
    bool valid = false;
    for (size_t i = 0u; i < sizeof(valid_topics) / sizeof(valid_topics[0]); ++i)
      if (strcmp(topic, valid_topics[i]) == 0)
        valid = true;
    if (!valid) {
      fprintf(stderr, "ERROR: unknown debug topic '%s'.\n", topic);
      return 64;
    }
  }
  if (!project_dir)
    project_dir = ".";
  Arena arena;
  arena_init(&arena, 65536u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!open_project_state(project_dir, &arena, &project, &state)) {
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignStateSnapshot snapshot = active_snapshot(&state);
  printf("Copper debug | project=%s | snapshot=%s\n", project.root_dir,
         snapshot == COPPER_DESIGN_STATE_CANDIDATE ? "candidate" : "committed");
  if (topic == NULL || strcmp(topic, "pipeline") == 0 ||
      strcmp(topic, "all") == 0) {
    for (unsigned i = 0u; i < (unsigned)COPPER_STAGE_COUNT; ++i) {
      CopperPipelineStageView view;
      CopperDesignStateError error;
      memset(&error, 0, sizeof(error));
      if (copper_design_state_get_pipeline_stage(
              &state, snapshot, (CopperPipelineStage)i, &view, &error) ==
          COPPER_DESIGN_STATE_OK)
        printf("STAGE %-24s %-12s %s\n", copper_pipeline_stage_name(view.stage),
               copper_pipeline_status_name(view.status),
               view.summary ? view.summary : "");
    }
  }
  if (topic == NULL || strcmp(topic, "all") == 0 ||
      strcmp(topic, "parts") == 0 || strcmp(topic, "topology") == 0 ||
      strcmp(topic, "circuit") == 0 || strcmp(topic, "mna") == 0 ||
      strcmp(topic, "board") == 0)
    print_artifacts(&state, snapshot, topic ? topic : "all");
  if (topic == NULL || strcmp(topic, "all") == 0 ||
      strcmp(topic, "parts") == 0 || strcmp(topic, "topology") == 0 ||
      strcmp(topic, "circuit") == 0 || strcmp(topic, "mna") == 0 ||
      strcmp(topic, "connectivity") == 0 || strcmp(topic, "dfm") == 0 ||
      strcmp(topic, "physics") == 0)
    print_evidence(&state, snapshot, topic ? topic : "all");
  if (topic == NULL || strcmp(topic, "parts") == 0 ||
      strcmp(topic, "topology") == 0 || strcmp(topic, "circuit") == 0 ||
      strcmp(topic, "mna") == 0 || strcmp(topic, "all") == 0)
    print_engineering_details(&state, snapshot, &arena, topic ? topic : "all");
  copper_design_state_close(&state);
  arena_destroy(&arena);
  return 0;
}

int copper_cli_status_command(int argc, char **argv) {
  const char *project_dir = arg_value(argc, argv, "--project");
  if (!project_dir)
    project_dir = ".";
  Arena arena;
  arena_init(&arena, 65536u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!open_project_state(project_dir, &arena, &project, &state)) {
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignStateSnapshot snapshot = active_snapshot(&state);
  CopperDesignStateSummary summary;
  CopperDesignStateError error;
  memset(&error, 0, sizeof(error));
  CopperDesignStateStatus status =
      copper_design_state_get_summary(&state, snapshot, &summary, &error);
  if (status != COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: cannot read state summary: %s\n", error.message);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }
  printf("Project: %s\nRoot: %s\nProject ID: %s\n", project.name,
         project.root_dir, copper_design_state_project_id(&state));
  printf("Active snapshot: %s R%06" PRIu64 "\n",
         snapshot == COPPER_DESIGN_STATE_CANDIDATE ? "candidate" : "committed",
         summary.revision);
  printf("Artifacts=%zu stale=%zu failed=%zu unverified=%zu\n",
         summary.artifact_count, summary.artifact_stale_count,
         summary.artifact_failed_count, summary.artifact_unverified_count);
  printf("Stages pass=%zu fail=%zu unverified=%zu stale=%zu\n",
         summary.pipeline_pass_count, summary.pipeline_fail_count,
         summary.pipeline_unverified_count, summary.pipeline_stale_count);
  printf("Evidence pass=%zu fail=%zu unverified=%zu stale=%zu warnings=%zu\n",
         summary.evidence_pass_count, summary.evidence_fail_count,
         summary.evidence_unverified_count, summary.evidence_stale_count,
         summary.evidence_warning_count);
  printf("Design State commit eligibility=%s | Manufacturing readiness=%s\n",
         summary.can_commit ? "YES" : "NO",
         summary.ready_for_manufacturing ? "YES" : "NO");
  copper_design_state_close(&state);
  arena_destroy(&arena);
  return 0;
}

int copper_cli_report_command(int argc, char **argv) {
  const char *project_dir = arg_value(argc, argv, "--project");
  const char *out_arg = arg_value(argc, argv, "--out");
  const char *snapshot_arg = arg_value(argc, argv, "--snapshot");
  if (!project_dir)
    project_dir = ".";
  Arena arena;
  arena_init(&arena, 65536u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!open_project_state(project_dir, &arena, &project, &state)) {
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignStateSnapshot snapshot = active_snapshot(&state);
  if (snapshot_arg) {
    if (strcmp(snapshot_arg, "candidate") == 0)
      snapshot = COPPER_DESIGN_STATE_CANDIDATE;
    else if (strcmp(snapshot_arg, "committed") == 0)
      snapshot = COPPER_DESIGN_STATE_COMMITTED;
    else {
      fprintf(stderr, "ERROR: --snapshot must be candidate or committed.\n");
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 64;
    }
  }
  if (snapshot == COPPER_DESIGN_STATE_CANDIDATE &&
      !copper_design_state_has_candidate(&state)) {
    fprintf(stderr, "ERROR: there is no active candidate snapshot.\n");
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 2;
  }
  char default_path[FS_PATH_MAX];
  if (!out_arg) {
    if (fs_path_join(default_path, sizeof(default_path), project.reports_dir,
                     snapshot == COPPER_DESIGN_STATE_CANDIDATE
                         ? "design_state_candidate.txt"
                         : "design_state_committed.txt") != FS_OK) {
      fprintf(stderr, "ERROR: report path is too long.\n");
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 1;
    }
    out_arg = default_path;
  }
  CopperDesignStateError error;
  memset(&error, 0, sizeof(error));
  CopperDesignStateStatus status =
      copper_design_state_write_report(&state, snapshot, out_arg, &error);
  if (status != COPPER_DESIGN_STATE_OK)
    fprintf(stderr, "ERROR: report write failed: %s\n", error.message);
  else
    printf("Design State report: %s\n", out_arg);
  copper_design_state_close(&state);
  arena_destroy(&arena);
  return status == COPPER_DESIGN_STATE_OK ? 0 : 1;
}

int copper_cli_check_command(int argc, char **argv) {
  if (argc != 3) {
    fprintf(stderr, "Usage: copper check <board.kicad_pcb>\n");
    return 64;
  }
  Arena arena;
  Board board;
  BoardDiag diag;
  arena_init(&arena, 65536u);
  if (board_load_kicad(argv[2], &arena, &board, &diag) != BOARD_OK ||
      board_validate(&board, &diag) != BOARD_OK) {
    fprintf(stderr, "FAIL: board structural validation: %s\n",
            diag.message[0] ? diag.message : "invalid board");
    arena_destroy(&arena);
    return 2;
  }
  puts("PASS: board structural validation (references and supported geometry)");
  printf("Board summary: nets=%zu footprints=%zu pads=%zu tracks=%zu arcs=%zu "
         "vias=%zu zones=%zu\n",
         board.net_count, board.footprint_count, board.pad_count,
         board.track_count, board.arc_track_count, board.via_count,
         board.zone_count);
  arena_destroy(&arena);
  puts("NOTE: this command does not run KiCad ERC/DRC or fabrication-rule DFM. "
       "Structural PASS is not a manufacturing pass.");
  char *connectivity_argv[5] = {"copper", "user", "connectivity", argv[2],
                                "--strict-exit"};
  puts("Connectivity analysis (separate from structural validation):");
  return copper_cli_user_connectivity_bridge(5, connectivity_argv);
}

int copper_cli_explain_command(int argc, char **argv) {
  if (argc < 3) {
    fprintf(
        stderr,
        "Usage: copper explain <evidence-key|artifact-key> [--project DIR]\n");
    return 64;
  }
  const char *project_dir = arg_value(argc, argv, "--project");
  if (!project_dir)
    project_dir = ".";
  const char *key = argv[2];
  Arena arena;
  arena_init(&arena, 65536u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!open_project_state(project_dir, &arena, &project, &state)) {
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignStateSnapshot snapshot = active_snapshot(&state);
  CopperDesignStateError error;
  CopperEvidenceView evidence;
  memset(&error, 0, sizeof(error));
  if (copper_design_state_get_evidence(&state, snapshot, key, &evidence,
                                       &error) == COPPER_DESIGN_STATE_OK) {
    printf("Evidence: %s\nVerdict: %s\nSeverity: %s\n", evidence.key,
           copper_evidence_verdict_name(evidence.verdict),
           copper_evidence_severity_name(evidence.severity));
    printf("Category: %s\nSubject: %s\nMetric: %s\nMessage: %s\n",
           copper_evidence_category_name(evidence.category),
           evidence.subject ? evidence.subject : "-",
           evidence.metric ? evidence.metric : "-",
           evidence.message ? evidence.message : "-");
    if (evidence.source_artifact_key)
      printf("Source artifact: %s\n", evidence.source_artifact_key);
    if (evidence.has_actual)
      printf("Actual: %.17g %s\n", evidence.actual,
             evidence.unit ? evidence.unit : "");
    if (evidence.has_lower_bound)
      printf("Lower bound: %.17g\n", evidence.lower_bound);
    if (evidence.has_upper_bound)
      printf("Upper bound: %.17g\n", evidence.upper_bound);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 0;
  }
  memset(&error, 0, sizeof(error));
  CopperArtifactView artifact;
  if (copper_design_state_get_artifact(&state, snapshot, key, &artifact,
                                       &error) == COPPER_DESIGN_STATE_OK) {
    printf("Artifact: %s\nType: %s\nStatus: %s\nFile state: %s\nPath: "
           "%s\nSHA-256: %s\n",
           artifact.key, copper_artifact_type_name(artifact.type),
           copper_artifact_status_name(artifact.status),
           copper_artifact_file_state_name(artifact.file_state),
           artifact.path ? artifact.path : "-",
           artifact.sha256 ? artifact.sha256 : "-");
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 0;
  }
  fprintf(stderr,
          "ERROR: no evidence or artifact with key '%s' in active snapshot.\n",
          key);
  copper_design_state_close(&state);
  arena_destroy(&arena);
  return 2;
}
