#include "catalogue_json.h"
#include "csv_reader.h"
#include "filesystem.h"
#include "json_extractor.h"
#include "part_catalogue.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CSV_LIMIT (64u * 1024u * 1024u)

static const char *const scalar_keys[] = {
    "id",    "kind",    "manufacturer", "mpn",       "symbol",   "footprint",
    "model", "package", "description",  "datasheet", "supplier", "lcsc_id"};
#define SCALAR_COUNT (sizeof(scalar_keys) / sizeof(scalar_keys[0]))
static bool append(IRNode *p, IRNode *c) {
  return p && c && ir_list_append(p, c) == IR_STATUS_OK;
}
static const char *string_at(const CopperJsonDocument *d, size_t t, Arena *a) {
  const char *s = NULL;
  return copper_json_token_string(d, t, a, &s) ? s : NULL;
}
static const char *str_field(const CopperJsonDocument *d, size_t t,
                             const char *k, Arena *a) {
  return string_at(d, copper_json_object_get(d, t, k), a);
}
static bool token_type(const CopperJsonDocument *d, size_t t,
                       CopperJsonType ty) {
  return t != COPPER_JSON_NO_TOKEN && t < d->token_count &&
         d->tokens[t].type == ty;
}
static bool add_text(Arena *a, IRNode *parent, const char *name,
                     const char *value) {
  IRNode *n = ir_node_list_named(a, name);
  return append(n, ir_node_string(a, value)) && append(parent, n);
}
static bool add_int(Arena *a, IRNode *parent, const char *name, int64_t value) {
  IRNode *n = ir_node_list_named(a, name);
  return append(n, ir_node_atom_i64(a, value)) && append(parent, n);
}
static IRNode *source_ir(Arena *a, const CopperJsonDocument *d, size_t t,
                         const char *head) {
  static const char *const fields[] = {"url",        "document", "revision",
                                       "page",       "status",   "verified_by",
                                       "verified_on"};
  if (!token_type(d, t, COPPER_JSON_OBJECT) ||
      !copper_json_object_keys_allowed(d, t, fields,
                                       sizeof(fields) / sizeof(fields[0])))
    return NULL;
  IRNode *n = ir_node_list_named(a, head);
  if (!n)
    return NULL;
  for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
    size_t v = copper_json_object_get(d, t, fields[i]);
    if (v == COPPER_JSON_NO_TOKEN)
      continue;
    if (strcmp(fields[i], "page") == 0) {
      int64_t x;
      if (!copper_json_token_i64(d, v, &x) || !add_int(a, n, fields[i], x))
        return NULL;
    } else {
      const char *s = string_at(d, v, a);
      if (!s || !add_text(a, n, fields[i], s))
        return NULL;
    }
  }
  return n;
}
static bool json_pins(Arena *a, const CopperJsonDocument *d, size_t t,
                      IRNode *part) {
  static const char *const keys[] = {"terminal", "symbol_pin", "footprint_pad",
                                     "unit", "body_style"};
  if (!token_type(d, t, COPPER_JSON_ARRAY))
    return false;
  IRNode *list = ir_node_list_named(a, "pins");
  if (!list)
    return false;
  for (size_t i = d->tokens[t].first_child; i != COPPER_JSON_NO_TOKEN;
       i = d->tokens[i].next_sibling) {
    if (!token_type(d, i, COPPER_JSON_OBJECT) ||
        !copper_json_object_keys_allowed(d, i, keys, 5))
      return false;
    IRNode *pin = ir_node_list_named(a, "pin");
    for (size_t k = 0; k < 3; ++k) {
      const char *s = str_field(d, i, keys[k], a);
      if (!s || !append(pin, ir_node_string(a, s)))
        return false;
    }
    for (size_t k = 3; k < 5; ++k) {
      size_t v = copper_json_object_get(d, i, keys[k]);
      if (v != COPPER_JSON_NO_TOKEN) {
        int64_t x;
        if (!copper_json_token_i64(d, v, &x) || !add_int(a, pin, keys[k], x))
          return false;
      }
    }
    if (!append(list, pin))
      return false;
  }
  return append(part, list);
}
static bool json_ratings(Arena *a, const CopperJsonDocument *d, size_t t,
                         IRNode *part) {
  static const char *const keys[] = {"name", "bound", "value", "unit",
                                     "source"};
  if (!token_type(d, t, COPPER_JSON_ARRAY))
    return false;
  IRNode *list = ir_node_list_named(a, "ratings");
  if (!list)
    return false;
  for (size_t i = d->tokens[t].first_child; i != COPPER_JSON_NO_TOKEN;
       i = d->tokens[i].next_sibling) {
    if (!token_type(d, i, COPPER_JSON_OBJECT) ||
        !copper_json_object_keys_allowed(d, i, keys, 5))
      return false;
    const char *name = str_field(d, i, "name", a),
               *bound = str_field(d, i, "bound", a),
               *unit = str_field(d, i, "unit", a);
    int64_t value;
    IRNode *r = ir_node_list_named(a, "rating"),
           *src = source_ir(a, d, copper_json_object_get(d, i, "source"),
                            "source");
    if (!name || !bound || !unit ||
        !copper_json_token_i64(d, copper_json_object_get(d, i, "value"),
                               &value) ||
        !append(r, ir_node_string(a, name)) ||
        !append(r, ir_node_string(a, bound)) ||
        !append(r, ir_node_atom_i64(a, value)) ||
        !append(r, ir_node_string(a, unit)) || !append(r, src) ||
        !append(list, r))
      return false;
  }
  return append(part, list);
}

static bool json_pin_specs(Arena *a, const CopperJsonDocument *d, size_t t,
                           IRNode *part) {
  static const char *const keys[] = {
      "unit", "body_style", "symbol_pin", "role", "operating_min_uv",
      "operating_max_uv", "absolute_min_uv", "absolute_max_uv",
      "max_current_ua", "source"};
  if (!token_type(d, t, COPPER_JSON_ARRAY))
    return false;
  IRNode *list = ir_node_list_named(a, "pin_specs");
  if (!list)
    return false;
  for (size_t i = d->tokens[t].first_child; i != COPPER_JSON_NO_TOKEN;
       i = d->tokens[i].next_sibling) {
    if (!token_type(d, i, COPPER_JSON_OBJECT) ||
        !copper_json_object_keys_allowed(d, i, keys,
                                         sizeof(keys) / sizeof(keys[0])))
      return false;
    int64_t unit = 0, body_style = 0;
    const char *symbol_pin = str_field(d, i, "symbol_pin", a);
    const char *role = str_field(d, i, "role", a);
    IRNode *spec = ir_node_list_named(a, "pin_spec");
    if (!symbol_pin || !role ||
        !copper_json_token_i64(d, copper_json_object_get(d, i, "unit"), &unit) ||
        !copper_json_token_i64(d, copper_json_object_get(d, i, "body_style"), &body_style) ||
        unit < 0 || unit > UINT32_MAX || body_style < 0 || body_style > UINT32_MAX ||
        !add_int(a, spec, "unit", unit) ||
        !add_int(a, spec, "body_style", body_style) ||
        !add_text(a, spec, "symbol_pin", symbol_pin) ||
        !add_text(a, spec, "role", role))
      return false;
    static const char *const numeric_fields[] = {
        "operating_min_uv", "operating_max_uv", "absolute_min_uv",
        "absolute_max_uv", "max_current_ua"};
    for (size_t k = 0; k < sizeof(numeric_fields) / sizeof(numeric_fields[0]); ++k) {
      size_t token = copper_json_object_get(d, i, numeric_fields[k]);
      if (token != COPPER_JSON_NO_TOKEN) {
        int64_t value = 0;
        if (!copper_json_token_i64(d, token, &value) ||
            !add_int(a, spec, numeric_fields[k], value))
          return false;
      }
    }
    size_t source_token = copper_json_object_get(d, i, "source");
    IRNode *source = source_ir(a, d, source_token, "source");
    if (!source || !append(spec, source) || !append(list, spec))
      return false;
  }
  return append(part, list);
}

IRNode *copper_catalogue_json_to_ir(Arena *a, const char *text, size_t length) {
  CopperJsonDocument d;
  CopperJsonError e;
  int64_t version;
  if (copper_json_parse(a, text, length, &d, &e) != COPPER_JSON_OK ||
      !token_type(&d, d.root, COPPER_JSON_OBJECT))
    return NULL;
  static const char *const top[] = {"schema",  "schema_version",
                                    "parts",   "source_sha256",
                                    "headers", "source_file"};
  if (!copper_json_object_keys_allowed(&d, d.root, top, 6))
    return NULL;
  const char *schema = str_field(&d, d.root, "schema", a);
  if (!schema || strcmp(schema, "copper.parts-json") ||
      !copper_json_token_i64(
          &d, copper_json_object_get(&d, d.root, "schema_version"), &version) ||
      version != 1)
    return NULL;
  size_t parts = copper_json_object_get(&d, d.root, "parts");
  if (!token_type(&d, parts, COPPER_JSON_ARRAY))
    return NULL;
  IRNode *root = ir_node_list_named(a, "copper_parts");
  if (!add_int(a, root, "schema", 2))
    return NULL;
  static const char *const keys[] = {"id",           "kind",
                                     "manufacturer", "mpn",
                                     "symbol",       "footprint",
                                     "model",        "package",
                                     "description",  "datasheet",
                                     "supplier",     "lcsc_id",
                                     "raw",          "identity_source",
                                     "pins",         "pin_specs",     "ratings",
                                     "aliases",      "source_row"};
  const char *digest = str_field(&d, d.root, "source_sha256", a);
  for (size_t i = d.tokens[parts].first_child; i != COPPER_JSON_NO_TOKEN;
       i = d.tokens[i].next_sibling) {
    if (!token_type(&d, i, COPPER_JSON_OBJECT) ||
        !copper_json_object_keys_allowed(&d, i, keys,
                                         sizeof(keys) / sizeof(keys[0])))
      return NULL;
    IRNode *p = ir_node_list_named(a, "part");
    if (!p)
      return NULL;
    for (size_t j = 0; j < SCALAR_COUNT; ++j) {
      size_t v = copper_json_object_get(&d, i, scalar_keys[j]);
      if (v == COPPER_JSON_NO_TOKEN)
        continue;
      const char *s = string_at(&d, v, a);
      if (!s || !*s || !add_text(a, p, scalar_keys[j], s))
        return NULL;
    }
    size_t t = copper_json_object_get(&d, i, "identity_source");
    if (t != COPPER_JSON_NO_TOKEN &&
        !append(p, source_ir(a, &d, t, "identity_source")))
      return NULL;
    t = copper_json_object_get(&d, i, "pins");
    if (t != COPPER_JSON_NO_TOKEN && !json_pins(a, &d, t, p))
      return NULL;
    t = copper_json_object_get(&d, i, "pin_specs");
    if (t != COPPER_JSON_NO_TOKEN && !json_pin_specs(a, &d, t, p))
      return NULL;
    t = copper_json_object_get(&d, i, "ratings");
    if (t != COPPER_JSON_NO_TOKEN && !json_ratings(a, &d, t, p))
      return NULL;
    t = copper_json_object_get(&d, i, "aliases");
    if (t != COPPER_JSON_NO_TOKEN) {
      if (!token_type(&d, t, COPPER_JSON_ARRAY))
        return NULL;
      IRNode *aliases = ir_node_list_named(a, "aliases");
      for (size_t j = d.tokens[t].first_child; j != COPPER_JSON_NO_TOKEN;
           j = d.tokens[j].next_sibling) {
        const char *s = string_at(&d, j, a);
        if (!s || !add_text(a, aliases, "alias", s))
          return NULL;
      }
      if (!append(p, aliases))
        return NULL;
    }
    /* Raw source cells remain in the original JSON and in the typed record's
       source IR as evidence, never as pin/ratings claims. */
    t = copper_json_object_get(&d, i, "raw");
    if (t != COPPER_JSON_NO_TOKEN) {
      if (!token_type(&d, t, COPPER_JSON_ARRAY))
        return NULL;
      IRNode *raw = ir_node_list_named(a, "csv_raw");
      for (size_t j = d.tokens[t].first_child; j != COPPER_JSON_NO_TOKEN;
           j = d.tokens[j].next_sibling) {
        const char *s = string_at(&d, j, a);
        if (!s || !append(raw, ir_node_string(a, s)))
          return NULL;
      }
      if (!append(p, raw))
        return NULL;
    }
    if (digest && !add_text(a, p, "csv_source_sha256", digest))
      return NULL;
    t = copper_json_object_get(&d, i, "source_row");
    if (t != COPPER_JSON_NO_TOKEN) {
      int64_t n;
      if (!copper_json_token_i64(&d, t, &n) || n < 2 ||
          !add_int(a, p, "csv_source_row", n))
        return NULL;
    }
    if (!append(root, p))
      return NULL;
  }
  return root;
}

typedef struct {
  char *data;
  size_t length, capacity;
  bool failed;
} Buffer;
static void byte(Buffer *b, char c) {
  if (b->failed)
    return;
  if (b->length >= CSV_LIMIT) {
    b->failed = true;
    return;
  }
  if (b->length + 1 >= b->capacity) {
    size_t n = b->capacity ? b->capacity * 2 : 4096;
    if (n > CSV_LIMIT + 1)
      n = CSV_LIMIT + 1;
    char *p = realloc(b->data, n);
    if (!p) {
      b->failed = true;
      return;
    }
    b->data = p;
    b->capacity = n;
  }
  b->data[b->length++] = c;
  b->data[b->length] = 0;
}
static void put(Buffer *b, const char *s) {
  while (*s)
    byte(b, *s++);
}
static void json_string(Buffer *b, const char *s) {
  byte(b, '"');
  while (*s) {
    unsigned char c = (unsigned char)*s++;
    if (c == '"' || c == '\\') {
      byte(b, '\\');
      byte(b, (char)c);
    } else if (c < 32) {
      char x[7];
      (void)snprintf(x, sizeof(x), "\\u%04x", (unsigned)c);
      put(b, x);
    } else
      byte(b, (char)c);
  }
  byte(b, '"');
}

static bool header_equal(const char *a, const char *b) {
  while (*a && *b) {
    if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++))
      return false;
  }
  return !*a && !*b;
}

typedef struct CsvHeaderAlias {
  const char *canonical;
  const char *alias;
} CsvHeaderAlias;

static const CsvHeaderAlias csv_header_aliases[] = {
    {"id", "part_id"},
    {"id", "copper_part_id"},
    {"kind", "component_kind"},
    {"kind", "part_kind"},
    {"manufacturer", "mfr"},
    {"manufacturer", "vendor"},
    {"mpn", "manufacturer_part_number"},
    {"mpn", "manufacturer part number"},
    {"mpn", "mfr_part_number"},
    {"symbol", "symbol_id"},
    {"symbol", "kicad_symbol"},
    {"symbol", "kicad_symbol_id"},
    {"footprint", "footprint_id"},
    {"footprint", "kicad_footprint"},
    {"footprint", "kicad_footprint_id"},
    {"footprint", "cad_footprint"},
    {"package", "jlc_package"},
    {"package", "case_package"},
    {"description", "part_description"},
    {"datasheet", "datasheet_url"},
    {"supplier", "supplier_name"},
    {"supplier", "provider"},
    {"lcsc_id", "lcsc_part_id"},
    {"lcsc_id", "lcsc_part_number"},
    {"lcsc_id", "jlc_id"}};

static bool canonical_field_for_map(const char *name, size_t length,
                                    size_t *out_index) {
  for (size_t i = 0; i < SCALAR_COUNT; ++i) {
    if (strlen(scalar_keys[i]) == length &&
        memcmp(scalar_keys[i], name, length) == 0) {
      *out_index = i;
      return true;
    }
  }
  return false;
}
bool copper_catalogue_csv_import(const char *source, const char *output,
                                 char delim, const char *const *maps,
                                 size_t map_count, size_t *rows,
                                 const char **message) {
  if (rows)
    *rows = 0;
  if (message)
    *message = "CSV import failed";
  if (!source || !output || !rows || !message ||
      (delim != ',' && delim != ';' && delim != '\t') || (map_count && !maps))
    return false;
  void *data = NULL;
  size_t length = 0;
  Arena headers_arena, row_arena;
  arena_init(&headers_arena, 65536);
  arena_init(&row_arena, 65536);
  Buffer b = {0};
  bool ok = false;
  if (fs_read_file(source, &data, &length) != FS_OK || !length ||
      length > CSV_LIMIT) {
    *message = "CSV missing, empty or exceeds 64 MiB";
    goto done;
  }
  const char *src = (const char *)data;
  size_t start_offset = 0u;
  if (length >= 3u && (unsigned char)src[0] == 0xef &&
      (unsigned char)src[1] == 0xbb && (unsigned char)src[2] == 0xbf) {
    start_offset = 3u;
  }
  CopperCsvReader csv;
  if (!copper_csv_reader_init(&csv, src, length, delim, start_offset)) {
    *message = "could not initialize CSV reader";
    goto done;
  }
  const char *headers[COPPER_CSV_MAX_COLUMNS];
  const char *cells[COPPER_CSV_MAX_COLUMNS];
  size_t nc = 0u;
  size_t csv_error_offset = 0u;
  CopperCsvStatus csv_status =
      copper_csv_reader_next(&csv, &headers_arena, headers,
                             COPPER_CSV_MAX_COLUMNS, &nc, &csv_error_offset);
  if (csv_status != COPPER_CSV_OK || nc == 0u) {
    *message = "invalid CSV header";
    goto done;
  }
  for (size_t i = 0; i < nc; ++i) {
    if (!*headers[i]) {
      *message = "empty CSV header";
      goto done;
    }
    for (size_t j = 0; j < i; ++j)
      if (header_equal(headers[i], headers[j])) {
        *message = "duplicate CSV header";
        goto done;
      }
  }
  size_t indices[SCALAR_COUNT];
  bool explicit_map[SCALAR_COUNT] = {0};
  for (size_t i = 0u; i < SCALAR_COUNT; ++i)
    indices[i] = SIZE_MAX;

  /* Explicit mappings are applied first so they can intentionally resolve
   * an otherwise ambiguous pair of canonical/alias headers. */
  for (size_t i = 0u; i < map_count; ++i) {
    const char *eq = strchr(maps[i], '=');
    if (!eq || eq == maps[i] || !eq[1]) {
      *message = "mapping must be field=header";
      goto done;
    }
    size_t field_index = SCALAR_COUNT;
    if (!canonical_field_for_map(maps[i], (size_t)(eq - maps[i]),
                                 &field_index) ||
        explicit_map[field_index]) {
      *message = "unknown or repeated mapping field";
      goto done;
    }
    explicit_map[field_index] = true;
    size_t header_matches = 0u;
    for (size_t j = 0u; j < nc; ++j) {
      if (copper_csv_header_equal_normalized(headers[j], eq + 1)) {
        indices[field_index] = j;
        ++header_matches;
      }
    }
    if (header_matches == 0u) {
      *message = "mapped CSV header not found";
      goto done;
    }
    if (header_matches > 1u) {
      *message = "explicit mapping header is ambiguous";
      goto done;
    }
  }

  /* Automatic matching is deterministic and rejects collisions rather than
   * choosing whichever vendor column happened to appear first. */
  for (size_t i = 0u; i < SCALAR_COUNT; ++i) {
    if (explicit_map[i])
      continue;
    size_t matches = 0u;
    for (size_t j = 0u; j < nc; ++j) {
      bool match =
          copper_csv_header_equal_normalized(headers[j], scalar_keys[i]);
      for (size_t a = 0u;
           a < sizeof(csv_header_aliases) / sizeof(csv_header_aliases[0]);
           ++a) {
        if (strcmp(csv_header_aliases[a].canonical, scalar_keys[i]) == 0 &&
            copper_csv_header_equal_normalized(headers[j],
                                               csv_header_aliases[a].alias))
          match = true;
      }
      if (match) {
        indices[i] = j;
        ++matches;
      }
    }
    if (matches > 1u) {
      *message = "ambiguous CSV headers map to the same catalogue field; use "
                 "an explicit --map field=header";
      goto done;
    }
  }
  unsigned char hash[FS_SHA256_SIZE];
  char hex[FS_SHA256_HEX_SIZE];
  fs_sha256_bytes(src, length, hash);
  fs_sha256_hex(hash, hex);
  put(&b, "{\"schema\":\"copper.parts-json\",\"schema_version\":1,\"source_"
          "sha256\":");
  json_string(&b, hex);
  put(&b, ",\"source_file\":");
  json_string(&b, source);
  put(&b, ",\"headers\":[");
  for (size_t i = 0; i < nc; ++i) {
    if (i)
      byte(&b, ',');
    json_string(&b, headers[i]);
  }
  put(&b, "],\"parts\":[");
  while (csv.cursor < length) {
    size_t count = 0u;
    size_t row_start = csv.cursor;

    arena_destroy(&row_arena);
    arena_init(&row_arena, 65536u);

    csv_status =
        copper_csv_reader_next(&csv, &row_arena, cells, COPPER_CSV_MAX_COLUMNS,
                               &count, &csv_error_offset);

    if (csv_status == COPPER_CSV_END)
      break;

    if (csv_status != COPPER_CSV_OK || count != nc) {
      static char csv_error[256];

      (void)snprintf(csv_error, sizeof(csv_error),
                     "malformed CSV row %zu at byte %zu: status=%s, expected "
                     "%zu columns, parsed %zu",
                     *rows + 2u,
                     csv_error_offset < row_start ? row_start
                                                  : csv_error_offset,
                     copper_csv_status_name(csv_status), nc, count);

      *message = csv_error;
      goto done;
    }

    if (*rows)
      byte(&b, ',');
    ++*rows;
    char row_num[48];
    (void)snprintf(row_num, sizeof(row_num), "{\"source_row\":%zu", *rows + 1);
    put(&b, row_num);
    for (size_t k = 0; k < SCALAR_COUNT; ++k) {
      if (indices[k] == SIZE_MAX || !*cells[indices[k]])
        continue;
      /* Inventory rows often use UNRESOLVED:<name> as an explicit status
       * marker. Preserve that cell in raw[], but do not expose it as a usable
       * KiCad footprint identifier to the downstream resolver. */
      if (k == 5u && strncmp(cells[indices[k]], "UNRESOLVED:", 11u) == 0)
        continue;
      byte(&b, ',');
      json_string(&b, scalar_keys[k]);
      byte(&b, ':');
      json_string(&b, cells[indices[k]]);
    }
    put(&b, ",\"raw\":[");
    for (size_t k = 0; k < nc; ++k) {
      if (k)
        byte(&b, ',');
      json_string(&b, cells[k]);
    }
    put(&b, "]}");
    if (b.failed) {
      *message = "normalized JSON exceeds 64 MiB or allocation failed";
      goto done;
    }
  }
  put(&b, "]}\n");
  if (b.failed || !*rows) {
    *message = "empty catalogue or JSON memory limit";
    goto done;
  }
  /* Existing authoritative C validation, including duplicate IDs and pin/rating
     schemas. The CSV parser never marks sources verified. */
  {
    Arena check;
    arena_init(&check, 65536);
    PartCatalogue cat;
    PartCatalogueError error;
    PartCatalogueStatus status =
        part_catalogue_parse(&check, b.data, b.length, &cat, &error);
    arena_destroy(&check);
    if (status != PART_CATALOGUE_OK) {
      *message = "mapped catalogue is not valid; map identity fields and "
                 "resolve duplicate or invalid IDs";
      goto done;
    }
  }
  if (fs_write_file_atomic_exclusive(output, b.data, b.length) != FS_OK) {
    *message = "could not exclusively write output JSON (already exists or "
               "invalid path)";
    goto done;
  }
  *message = "CSV imported; mapped records remain unverified";
  ok = true;
done:
  free(data);
  free(b.data);
  arena_destroy(&headers_arena);
  arena_destroy(&row_arena);
  return ok;
}
