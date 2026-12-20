#include "pin_review_csv.h"

#include "csv_reader.h"
#include "filesystem.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum PinCsvColumn {
  PIN_CSV_REFERENCE = 0,
  PIN_CSV_PART_ID,
  PIN_CSV_MANUFACTURER,
  PIN_CSV_MPN,
  PIN_CSV_PACKAGE,
  PIN_CSV_PACKAGE_VARIANT,
  PIN_CSV_SYMBOL_PIN,
  PIN_CSV_FOOTPRINT_PAD,
  PIN_CSV_LOGICAL_TERMINAL,
  PIN_CSV_DATASHEET_PIN_NAME,
  PIN_CSV_BOARD_USE_CANDIDATE,
  PIN_CSV_UNIT,
  PIN_CSV_BODY_STYLE,
  PIN_CSV_NET,
  PIN_CSV_NO_CONNECT,
  PIN_CSV_SOURCE_NOTE,
  PIN_CSV_COLUMN_COUNT
} PinCsvColumn;

typedef struct PinCsvColumnSpec {
  const char *const *aliases;
  size_t alias_count;
} PinCsvColumnSpec;

static const char *const aliases_reference[] = {
    "reference", "ref", "designator", "component_ref", "component_reference"};

static const char *const aliases_part_id[] = {"part_id", "catalogue_id",
                                              "catalog_id", "copper_part_id"};

static const char *const aliases_manufacturer[] = {"manufacturer", "maker"};

static const char *const aliases_mpn[] = {"mpn", "manufacturer_part_number",
                                          "manufacturer part number"};

static const char *const aliases_package[] = {"package", "package_name",
                                              "package_type"};

static const char *const aliases_package_variant[] = {
    "package_variant", "variant", "orderable_variant"};

static const char *const aliases_symbol_pin[] = {
    "kicad_symbol_pin", "symbol_pin", "symbol_pin_number", "pin_number", "pin"};

static const char *const aliases_footprint_pad[] = {
    "footprint_pad", "pad_number", "pad", "package_pin"};

static const char *const aliases_logical_terminal[] = {
    "logical_terminal", "terminal", "logical_pin", "terminal_name"};

static const char *const aliases_datasheet_pin_name[] = {
    "datasheet_pin_name", "datasheet_pin", "pin_name"};

static const char *const aliases_board_use_candidate[] = {
    "board_use_candidate", "board_use", "intended_use"};

static const char *const aliases_unit[] = {"symbol_unit", "unit"};

static const char *const aliases_body_style[] = {
    "body_style", "symbol_body_style", "bodystyle"};

static const char *const aliases_net[] = {"net", "net_name", "net_id"};

static const char *const aliases_no_connect[] = {"no_connect",
                                                 "no_connect_flag", "nc"};

static const char *const aliases_source_note[] = {
    "source", "source_note", "datasheet_source", "citation"};

static const PinCsvColumnSpec column_specs[PIN_CSV_COLUMN_COUNT] = {
    {aliases_reference,
     sizeof(aliases_reference) / sizeof(aliases_reference[0])},

    {aliases_part_id, sizeof(aliases_part_id) / sizeof(aliases_part_id[0])},

    {aliases_manufacturer,
     sizeof(aliases_manufacturer) / sizeof(aliases_manufacturer[0])},

    {aliases_mpn, sizeof(aliases_mpn) / sizeof(aliases_mpn[0])},

    {aliases_package, sizeof(aliases_package) / sizeof(aliases_package[0])},

    {aliases_package_variant,
     sizeof(aliases_package_variant) / sizeof(aliases_package_variant[0])},

    {aliases_symbol_pin,
     sizeof(aliases_symbol_pin) / sizeof(aliases_symbol_pin[0])},

    {aliases_footprint_pad,
     sizeof(aliases_footprint_pad) / sizeof(aliases_footprint_pad[0])},

    {aliases_logical_terminal,
     sizeof(aliases_logical_terminal) / sizeof(aliases_logical_terminal[0])},

    {aliases_datasheet_pin_name, sizeof(aliases_datasheet_pin_name) /
                                     sizeof(aliases_datasheet_pin_name[0])},

    {aliases_board_use_candidate, sizeof(aliases_board_use_candidate) /
                                      sizeof(aliases_board_use_candidate[0])},

    {aliases_unit, sizeof(aliases_unit) / sizeof(aliases_unit[0])},

    {aliases_body_style,
     sizeof(aliases_body_style) / sizeof(aliases_body_style[0])},

    {aliases_net, sizeof(aliases_net) / sizeof(aliases_net[0])},

    {aliases_no_connect,
     sizeof(aliases_no_connect) / sizeof(aliases_no_connect[0])},

    {aliases_source_note,
     sizeof(aliases_source_note) / sizeof(aliases_source_note[0])}};

typedef struct PinCsvMappingVector {
  CopperPinMappingProposal *items;
  size_t count;
  size_t capacity;
} PinCsvMappingVector;

typedef struct PinCsvNetVector {
  CopperNetProposal *items;
  size_t count;
  size_t capacity;
} PinCsvNetVector;

typedef struct PinCsvIssueVector {
  CopperPinReviewCsvIssue *items;
  size_t count;
  size_t capacity;
} PinCsvIssueVector;

static const char *trim_view(const char *value) {
  if (!value)
    return "";

  while (*value == ' ' || *value == '\t' || *value == '\r' || *value == '\n') {
    ++value;
  }

  return value;
}

static size_t trimmed_length(const char *value) {
  const char *start = trim_view(value);
  size_t length = strlen(start);

  while (length > 0u &&
         (start[length - 1u] == ' ' || start[length - 1u] == '\t' ||
          start[length - 1u] == '\r' || start[length - 1u] == '\n')) {
    --length;
  }

  return length;
}

static bool has_value(const char *value) {
  return value && trimmed_length(value) != 0u;
}

static const char *arena_copy_trimmed(Arena *arena, const char *value) {
  if (!arena || !value)
    return NULL;

  const char *start = trim_view(value);
  size_t length = trimmed_length(value);

  if (length == 0u)
    return NULL;

  if (length == SIZE_MAX)
    return NULL;

  char *copy = (char *)arena_alloc(arena, length + 1u);

  if (!copy)
    return NULL;

  memcpy(copy, start, length);
  copy[length] = '\0';

  return copy;
}

static bool grow_vector(void **items, size_t *capacity, size_t count,
                        size_t element_size) {
  if (!items || !capacity || element_size == 0u)
    return false;

  if (count < *capacity)
    return true;

  size_t next = *capacity ? *capacity * 2u : 16u;

  if (next < *capacity || next > SIZE_MAX / element_size) {
    return false;
  }

  void *memory = realloc(*items, next * element_size);

  if (!memory)
    return false;

  *items = memory;
  *capacity = next;

  return true;
}

static bool push_mapping(PinCsvMappingVector *vector,
                         const CopperPinMappingProposal *proposal) {
  if (!grow_vector((void **)&vector->items, &vector->capacity, vector->count,
                   sizeof(*vector->items))) {
    return false;
  }

  vector->items[vector->count++] = *proposal;
  return true;
}

static bool push_net(PinCsvNetVector *vector,
                     const CopperNetProposal *proposal) {
  if (!grow_vector((void **)&vector->items, &vector->capacity, vector->count,
                   sizeof(*vector->items))) {
    return false;
  }

  vector->items[vector->count++] = *proposal;
  return true;
}

static bool push_issue(PinCsvIssueVector *vector, size_t row,
                       CopperPinReviewCsvIssueCode code, const char *message) {
  if (!grow_vector((void **)&vector->items, &vector->capacity, vector->count,
                   sizeof(*vector->items))) {
    return false;
  }

  CopperPinReviewCsvIssue *issue = &vector->items[vector->count++];

  issue->source_row = row;
  issue->code = code;
  issue->message = message;

  return true;
}

static int resolve_column(const char *const *headers, size_t header_count,
                          PinCsvColumn column) {
  int found = -1;

  const PinCsvColumnSpec *spec = &column_specs[column];

  for (size_t i = 0; i < header_count; ++i) {
    for (size_t a = 0; a < spec->alias_count; ++a) {
      if (!copper_csv_header_equal_normalized(headers[i], spec->aliases[a])) {
        continue;
      }

      /*
       * Two columns claiming the same semantic role are
       * rejected. Choosing one would be nondeterministic.
       */
      if (found >= 0 && found != (int)i)
        return -2;

      found = (int)i;
    }
  }

  return found;
}

static bool parse_u32(const char *text, uint32_t *out_value) {
  if (!has_value(text) || !out_value)
    return false;

  const char *value = trim_view(text);
  char *end = NULL;

  errno = 0;
  unsigned long parsed = strtoul(value, &end, 10);

  if (errno != 0 || end == value || parsed > UINT32_MAX)
    return false;

  while (*end == ' ' || *end == '\t')
    ++end;

  if (*end != '\0')
    return false;

  *out_value = (uint32_t)parsed;
  return true;
}

static int parse_boolean(const char *text) {
  if (!has_value(text))
    return 0;

  const char *value = trim_view(text);

  if (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
      strcmp(value, "TRUE") == 0 || strcmp(value, "yes") == 0 ||
      strcmp(value, "YES") == 0 || strcmp(value, "y") == 0 ||
      strcmp(value, "Y") == 0 || strcmp(value, "x") == 0 ||
      strcmp(value, "X") == 0 || strcmp(value, "nc") == 0 ||
      strcmp(value, "NC") == 0) {
    return 1;
  }

  if (strcmp(value, "0") == 0 || strcmp(value, "false") == 0 ||
      strcmp(value, "FALSE") == 0 || strcmp(value, "no") == 0 ||
      strcmp(value, "NO") == 0 || strcmp(value, "n") == 0 ||
      strcmp(value, "N") == 0) {
    return 0;
  }

  return -1;
}

static char detect_delimiter(const char *data, size_t length) {
  size_t counts[3] = {0u, 0u, 0u};
  bool quoted = false;

  for (size_t i = 0; i < length; ++i) {
    char c = data[i];

    if (c == '"') {
      if (quoted && i + 1u < length && data[i + 1u] == '"') {
        ++i;
        continue;
      }

      quoted = !quoted;
      continue;
    }

    if (!quoted) {
      if (c == ',')
        ++counts[0];
      else if (c == ';')
        ++counts[1];
      else if (c == '\t')
        ++counts[2];
      else if (c == '\r' || c == '\n')
        break;
    }
  }

  if (counts[1] > counts[0] && counts[1] >= counts[2])
    return ';';

  if (counts[2] > counts[0] && counts[2] > counts[1])
    return '\t';

  return ',';
}

static const char *field_at(const char **fields, size_t field_count,
                            const int *columns, PinCsvColumn column) {
  int index = columns[column];

  if (index < 0 || (size_t)index >= field_count)
    return NULL;

  return fields[index];
}

static CopperPinEvidence *
make_evidence(Arena *arena, const char *source_path, const char *source_hash,
              size_t source_row, CopperPinEvidenceKind kind,
              const char *source_field, const char *raw_value) {
  CopperPinEvidence *evidence =
      (CopperPinEvidence *)arena_alloc(arena, sizeof(*evidence));

  if (!evidence)
    return NULL;

  memset(evidence, 0, sizeof(*evidence));

  evidence->kind = kind;
  evidence->source_path = source_path;
  evidence->source_sha256 = source_hash;
  evidence->source_row = source_row;
  evidence->source_field = arena_copy_trimmed(arena, source_field);
  evidence->raw_value = arena_copy_trimmed(arena, raw_value);

  if (!evidence->source_field || !evidence->raw_value)
    return NULL;

  return evidence;
}

static bool column_is_present(const int *columns, PinCsvColumn column) {
  return columns[column] >= 0;
}

static bool copy_mapping_row(Arena *arena, const char **fields,
                             size_t field_count, const int *columns,
                             const char *source_path, const char *source_hash,
                             size_t source_row, CopperPinMappingProposal *out) {
  memset(out, 0, sizeof(*out));

  const char *reference =
      field_at(fields, field_count, columns, PIN_CSV_REFERENCE);
  const char *part_id = field_at(fields, field_count, columns, PIN_CSV_PART_ID);
  const char *manufacturer =
      field_at(fields, field_count, columns, PIN_CSV_MANUFACTURER);
  const char *mpn = field_at(fields, field_count, columns, PIN_CSV_MPN);
  const char *package = field_at(fields, field_count, columns, PIN_CSV_PACKAGE);
  const char *variant =
      field_at(fields, field_count, columns, PIN_CSV_PACKAGE_VARIANT);
  const char *symbol_pin =
      field_at(fields, field_count, columns, PIN_CSV_SYMBOL_PIN);
  const char *pad =
      field_at(fields, field_count, columns, PIN_CSV_FOOTPRINT_PAD);
  const char *terminal =
      field_at(fields, field_count, columns, PIN_CSV_LOGICAL_TERMINAL);
  const char *datasheet_name =
      field_at(fields, field_count, columns, PIN_CSV_DATASHEET_PIN_NAME);
  const char *board_use =
      field_at(fields, field_count, columns, PIN_CSV_BOARD_USE_CANDIDATE);
  const char *source_note =
      field_at(fields, field_count, columns, PIN_CSV_SOURCE_NOTE);

  out->scope = has_value(reference)
                   ? COPPER_PIN_MAPPING_SCOPE_COMPONENT_INSTANCE
                   : COPPER_PIN_MAPPING_SCOPE_PART_DEFINITION;

  out->reference = arena_copy_trimmed(arena, reference);
  out->part_id = arena_copy_trimmed(arena, part_id);
  out->manufacturer = arena_copy_trimmed(arena, manufacturer);
  out->mpn = arena_copy_trimmed(arena, mpn);
  out->package = arena_copy_trimmed(arena, package);
  out->package_variant = arena_copy_trimmed(arena, variant);

  out->symbol_pin = arena_copy_trimmed(arena, symbol_pin);
  out->footprint_pad = arena_copy_trimmed(arena, pad);
  out->logical_terminal = arena_copy_trimmed(arena, terminal);
  out->datasheet_pin_name = arena_copy_trimmed(arena, datasheet_name);
  out->board_use_candidate = arena_copy_trimmed(arena, board_use);

  if (!out->symbol_pin)
    return false;

  if ((has_value(reference) && !out->reference) ||
      (has_value(part_id) && !out->part_id) ||
      (has_value(manufacturer) && !out->manufacturer) ||
      (has_value(mpn) && !out->mpn) || (has_value(package) && !out->package) ||
      (has_value(variant) && !out->package_variant) ||
      (has_value(pad) && !out->footprint_pad) ||
      (has_value(terminal) && !out->logical_terminal) ||
      (has_value(datasheet_name) && !out->datasheet_pin_name) ||
      (has_value(board_use) && !out->board_use_candidate)) {
    return false;
  }

  const char *unit_text = field_at(fields, field_count, columns, PIN_CSV_UNIT);

  if (has_value(unit_text)) {
    if (!parse_u32(unit_text, &out->symbol_unit))
      return false;

    out->has_symbol_unit = true;
  }

  const char *body_text =
      field_at(fields, field_count, columns, PIN_CSV_BODY_STYLE);

  if (has_value(body_text)) {
    if (!parse_u32(body_text, &out->body_style))
      return false;

    out->has_body_style = true;
  }

  const char *raw_evidence = has_value(source_note) ? source_note : symbol_pin;

  const char *evidence_field =
      has_value(source_note) ? "source" : "kicad_symbol_pin";

  CopperPinEvidence *evidence =
      make_evidence(arena, source_path, source_hash, source_row,
                    COPPER_PIN_EVIDENCE_CSV_ROW, evidence_field, raw_evidence);

  if (!evidence)
    return false;

  out->evidence = evidence;
  out->evidence_count = 1u;
  out->review_state = COPPER_PIN_REVIEW_PENDING;

  return true;
}

static bool copy_net_row(Arena *arena, const char **fields, size_t field_count,
                         const int *columns, const char *source_path,
                         const char *source_hash, size_t source_row,
                         CopperNetProposal *out) {
  memset(out, 0, sizeof(*out));

  const char *reference =
      field_at(fields, field_count, columns, PIN_CSV_REFERENCE);
  const char *symbol_pin =
      field_at(fields, field_count, columns, PIN_CSV_SYMBOL_PIN);
  const char *net = field_at(fields, field_count, columns, PIN_CSV_NET);
  const char *no_connect =
      field_at(fields, field_count, columns, PIN_CSV_NO_CONNECT);

  int nc = parse_boolean(no_connect);

  if (nc < 0)
    return false;

  if (nc && has_value(net))
    return false;

  out->reference = arena_copy_trimmed(arena, reference);
  out->symbol_pin = arena_copy_trimmed(arena, symbol_pin);

  if (!out->reference || !out->symbol_pin)
    return false;

  if (nc) {
    out->kind = COPPER_NET_PROPOSAL_NO_CONNECT;
    out->net_name = NULL;
  } else {
    out->kind = COPPER_NET_PROPOSAL_ASSIGN_NET;
    out->net_name = arena_copy_trimmed(arena, net);

    if (!out->net_name)
      return false;
  }

  const char *raw_value = nc ? no_connect : net;
  const char *source_field = nc ? "no_connect" : "net";

  CopperPinEvidence *evidence =
      make_evidence(arena, source_path, source_hash, source_row,
                    COPPER_PIN_EVIDENCE_CSV_ROW, source_field, raw_value);

  if (!evidence)
    return false;

  out->evidence = evidence;
  out->evidence_count = 1u;
  out->review_state = COPPER_PIN_REVIEW_PENDING;

  return true;
}

CopperPinReviewCsvStatus
copper_pin_review_csv_load(Arena *arena, const char *source_path,
                           const CopperPinReviewCsvOptions *options,
                           CopperPinReviewCsvReport *out) {
  if (!arena || !source_path || !out)
    return COPPER_PIN_REVIEW_CSV_ERR_ARGUMENT;

  memset(out, 0, sizeof(*out));

  PinCsvMappingVector mappings = {0};
  PinCsvNetVector nets = {0};
  PinCsvIssueVector issues = {0};

  Arena header_arena;
  Arena row_arena;

  arena_init(&header_arena, 4096u);
  arena_init(&row_arena, 65536u);

  CopperPinReviewCsvStatus result = COPPER_PIN_REVIEW_CSV_OK;

  char resolved_path[FS_PATH_MAX];
  char source_hash[FS_SHA256_HEX_SIZE];

  FsStatus fs_status = fs_path_resolve_existing(
      resolved_path, sizeof(resolved_path), source_path);

  if (fs_status != FS_OK || !fs_file_exists(resolved_path)) {
    result = COPPER_PIN_REVIEW_CSV_ERR_IO;
    goto cleanup;
  }

  fs_status = fs_sha256_file_hex(resolved_path, source_hash);

  if (fs_status != FS_OK) {
    result = COPPER_PIN_REVIEW_CSV_ERR_IO;
    goto cleanup;
  }

  if (options && options->expected_sha256 &&
      strcmp(options->expected_sha256, source_hash) != 0) {
    result = COPPER_PIN_REVIEW_CSV_ERR_HASH_MISMATCH;
    goto cleanup;
  }

  out->source_path = arena_copy_trimmed(arena, resolved_path);
  out->source_sha256 = arena_copy_trimmed(arena, source_hash);

  if (!out->source_path || !out->source_sha256) {
    result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
    goto cleanup;
  }

  const unsigned char *file_data = NULL;
  size_t file_length = 0u;

  fs_status =
      fs_read_file_arena(arena, resolved_path, &file_data, &file_length);

  if (fs_status != FS_OK) {
    result = fs_status == FS_ERR_OUT_OF_MEMORY
                 ? COPPER_PIN_REVIEW_CSV_ERR_MEMORY
                 : COPPER_PIN_REVIEW_CSV_ERR_IO;
    goto cleanup;
  }

  size_t start_offset = 0u;

  if (file_length >= 3u && file_data[0] == 0xef && file_data[1] == 0xbb &&
      file_data[2] == 0xbf) {
    start_offset = 3u;
  }

  char delimiter = options ? options->delimiter : 0;

  if (delimiter == 0)
    delimiter = detect_delimiter((const char *)file_data + start_offset,
                                 file_length - start_offset);

  CopperCsvReader reader;

  if (!copper_csv_reader_init(&reader, (const char *)file_data, file_length,
                              delimiter, start_offset)) {
    result = COPPER_PIN_REVIEW_CSV_ERR_CSV;
    goto cleanup;
  }

  const char *headers[COPPER_CSV_MAX_COLUMNS];
  const char *fields[COPPER_CSV_MAX_COLUMNS];

  size_t header_count = 0u;
  size_t error_offset = 0u;

  CopperCsvStatus csv_status = copper_csv_reader_next(
      &reader, &header_arena, headers, COPPER_CSV_MAX_COLUMNS, &header_count,
      &error_offset);

  if (csv_status != COPPER_CSV_OK || header_count == 0u) {
    result = COPPER_PIN_REVIEW_CSV_ERR_CSV;
    goto cleanup;
  }

  int columns[PIN_CSV_COLUMN_COUNT];

  for (size_t i = 0; i < PIN_CSV_COLUMN_COUNT; ++i) {
    columns[i] = resolve_column(headers, header_count, (PinCsvColumn)i);

    if (columns[i] == -2) {
      result = COPPER_PIN_REVIEW_CSV_ERR_SCHEMA;
      goto cleanup;
    }
  }

  /*
   * At least a symbol-pin column must exist.
   * This adapter handles pinout and instance connectivity rows.
   */
  if (!column_is_present(columns, PIN_CSV_SYMBOL_PIN)) {
    result = COPPER_PIN_REVIEW_CSV_ERR_SCHEMA;
    goto cleanup;
  }

  const bool has_mapping_columns =
      column_is_present(columns, PIN_CSV_FOOTPRINT_PAD) ||
      column_is_present(columns, PIN_CSV_LOGICAL_TERMINAL) ||
      column_is_present(columns, PIN_CSV_DATASHEET_PIN_NAME);

  const bool has_connectivity_columns =
      column_is_present(columns, PIN_CSV_NET) ||
      column_is_present(columns, PIN_CSV_NO_CONNECT);

  if (!has_mapping_columns && !has_connectivity_columns) {
    result = COPPER_PIN_REVIEW_CSV_ERR_SCHEMA;
    goto cleanup;
  }

  size_t logical_row = 1u;

  for (;;) {
    arena_reset(&row_arena);

    size_t field_count = 0u;

    csv_status = copper_csv_reader_next(&reader, &row_arena, fields,
                                        COPPER_CSV_MAX_COLUMNS, &field_count,
                                        &error_offset);

    if (csv_status == COPPER_CSV_END)
      break;

    if (csv_status != COPPER_CSV_OK || field_count != header_count) {
      result = COPPER_PIN_REVIEW_CSV_ERR_CSV;
      goto cleanup;
    }

    ++logical_row;

    if (out->records_read >= COPPER_PIN_REVIEW_CSV_MAX_ROWS) {
      result = COPPER_PIN_REVIEW_CSV_ERR_LIMIT;
      goto cleanup;
    }

    ++out->records_read;

    const char *symbol_pin =
        field_at(fields, field_count, columns, PIN_CSV_SYMBOL_PIN);

    const char *pad =
        field_at(fields, field_count, columns, PIN_CSV_FOOTPRINT_PAD);

    const char *terminal =
        field_at(fields, field_count, columns, PIN_CSV_LOGICAL_TERMINAL);

    const char *datasheet_name =
        field_at(fields, field_count, columns, PIN_CSV_DATASHEET_PIN_NAME);

    const char *reference =
        field_at(fields, field_count, columns, PIN_CSV_REFERENCE);

    const char *net = field_at(fields, field_count, columns, PIN_CSV_NET);

    const char *no_connect =
        field_at(fields, field_count, columns, PIN_CSV_NO_CONNECT);

    bool mapping_row =
        has_value(symbol_pin) &&
        (has_value(pad) || has_value(terminal) || has_value(datasheet_name));

    bool connectivity_row = has_value(net) || has_value(no_connect);

    bool row_created_something = false;

    if (mapping_row) {
      bool selectors_valid = true;

      const char *unit_text =
          field_at(fields, field_count, columns, PIN_CSV_UNIT);

      const char *body_text =
          field_at(fields, field_count, columns, PIN_CSV_BODY_STYLE);

      uint32_t parsed_selector;

      if (has_value(unit_text) && !parse_u32(unit_text, &parsed_selector)) {
        if (!push_issue(&issues, logical_row,
                        COPPER_PIN_REVIEW_CSV_ISSUE_INVALID_UNIT,
                        "Invalid symbol unit selector.")) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        selectors_valid = false;
      }

      if (has_value(body_text) && !parse_u32(body_text, &parsed_selector)) {
        if (!push_issue(&issues, logical_row,
                        COPPER_PIN_REVIEW_CSV_ISSUE_INVALID_BODY_STYLE,
                        "Invalid symbol body-style selector.")) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        selectors_valid = false;
      }

      if (!selectors_valid)
        result = COPPER_PIN_REVIEW_CSV_PARTIAL;

      if (selectors_valid) {
        CopperPinMappingProposal proposal;

        if (!copy_mapping_row(arena, fields, field_count, columns,
                              out->source_path, out->source_sha256, logical_row,
                              &proposal)) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        if (!has_value(reference) && !has_value(proposal.part_id) &&
            !has_value(proposal.mpn) && !has_value(proposal.manufacturer)) {
          ++out->unbound_part_profiles;

          if (!push_issue(&issues, logical_row,
                          COPPER_PIN_REVIEW_CSV_ISSUE_UNBOUND_PART_PROFILE,
                          "Part-level pinout has no part, MPN or "
                          "manufacturer selector; it remains unbound.")) {
            result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
            goto cleanup;
          }

          result = COPPER_PIN_REVIEW_CSV_PARTIAL;
        }

        if (!push_mapping(&mappings, &proposal)) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        ++out->mapping_proposals_created;
        row_created_something = true;
      }
    }

    if (connectivity_row) {
      int nc = parse_boolean(no_connect);

      if (nc < 0) {
        if (!push_issue(
                &issues, logical_row,
                COPPER_PIN_REVIEW_CSV_ISSUE_INVALID_NO_CONNECT,
                "no_connect must be empty, true/false, yes/no, 1/0 or X.")) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        result = COPPER_PIN_REVIEW_CSV_PARTIAL;

      } else if (nc && has_value(net)) {
        if (!push_issue(&issues, logical_row,
                        COPPER_PIN_REVIEW_CSV_ISSUE_NET_NO_CONNECT_CONFLICT,
                        "Row declares both a net and no-connect; no "
                        "connectivity proposal was created.")) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        out->has_conflicts = true;
        result = COPPER_PIN_REVIEW_CSV_PARTIAL;

      } else if (!has_value(reference)) {
        if (!push_issue(
                &issues, logical_row,
                COPPER_PIN_REVIEW_CSV_ISSUE_CONNECTIVITY_MISSING_REFERENCE,
                "Connectivity rows require a component reference; part-level "
                "pinouts cannot assign instance nets.")) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        result = COPPER_PIN_REVIEW_CSV_PARTIAL;

      } else if (!has_value(symbol_pin)) {
        if (!push_issue(&issues, logical_row,
                        COPPER_PIN_REVIEW_CSV_ISSUE_CONNECTIVITY_MISSING_PIN,
                        "Connectivity rows require a symbol pin number.")) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        result = COPPER_PIN_REVIEW_CSV_PARTIAL;

      } else if (nc || has_value(net)) {
        CopperNetProposal proposal;

        if (!copy_net_row(arena, fields, field_count, columns, out->source_path,
                          out->source_sha256, logical_row, &proposal)) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        if (!push_net(&nets, &proposal)) {
          result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
          goto cleanup;
        }

        ++out->net_proposals_created;
        row_created_something = true;
      }
    }

    if (!row_created_something)
      ++out->ignored_rows;
  }

  /*
   * Verify the source file was not modified during parsing before publishing.
   */
  char final_source_hash[FS_SHA256_HEX_SIZE];

  if (fs_sha256_file_hex(resolved_path, final_source_hash) != FS_OK ||
      strcmp(final_source_hash, source_hash) != 0) {
    result = COPPER_PIN_REVIEW_CSV_ERR_HASH_MISMATCH;
    goto cleanup;
  }

  /*
   * Publish stable arrays into the caller's Arena.
   */
  if (mappings.count) {
    out->bundle.mapping_proposals =
        (CopperPinMappingProposal *)arena_alloc_array(
            arena, sizeof(*out->bundle.mapping_proposals), mappings.count);

    if (!out->bundle.mapping_proposals) {
      result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
      goto cleanup;
    }

    memcpy(out->bundle.mapping_proposals, mappings.items,
           mappings.count * sizeof(*mappings.items));
  }

  if (nets.count) {
    out->bundle.net_proposals = (CopperNetProposal *)arena_alloc_array(
        arena, sizeof(*out->bundle.net_proposals), nets.count);

    if (!out->bundle.net_proposals) {
      result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
      goto cleanup;
    }

    memcpy(out->bundle.net_proposals, nets.items,
           nets.count * sizeof(*nets.items));
  }

  if (issues.count) {
    out->issues = (CopperPinReviewCsvIssue *)arena_alloc_array(
        arena, sizeof(*out->issues), issues.count);

    if (!out->issues) {
      result = COPPER_PIN_REVIEW_CSV_ERR_MEMORY;
      goto cleanup;
    }

    memcpy(out->issues, issues.items, issues.count * sizeof(*issues.items));
  }

  out->bundle.mapping_proposal_count = mappings.count;
  out->bundle.net_proposal_count = nets.count;

  out->bundle.source_files_unchanged = true;
  out->bundle.all_proposals_reviewed = mappings.count == 0u && nets.count == 0u;

  out->issue_count = issues.count;

cleanup:
  free(mappings.items);
  free(nets.items);
  free(issues.items);

  arena_destroy(&header_arena);
  arena_destroy(&row_arena);

  return result;
}

const char *copper_pin_review_csv_status_name(CopperPinReviewCsvStatus status) {
  switch (status) {
  case COPPER_PIN_REVIEW_CSV_OK:
    return "ok";
  case COPPER_PIN_REVIEW_CSV_PARTIAL:
    return "partial";
  case COPPER_PIN_REVIEW_CSV_ERR_ARGUMENT:
    return "argument";
  case COPPER_PIN_REVIEW_CSV_ERR_IO:
    return "io";
  case COPPER_PIN_REVIEW_CSV_ERR_HASH_MISMATCH:
    return "hash-mismatch";
  case COPPER_PIN_REVIEW_CSV_ERR_CSV:
    return "csv";
  case COPPER_PIN_REVIEW_CSV_ERR_SCHEMA:
    return "schema";
  case COPPER_PIN_REVIEW_CSV_ERR_MEMORY:
    return "memory";
  case COPPER_PIN_REVIEW_CSV_ERR_LIMIT:
    return "limit";
  default:
    return "unknown";
  }
}
