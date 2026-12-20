#include "copper_r3_kicad_adapter.h"

#include "filesystem.h"
#include "sha256.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define R3_ADAPTER_JSON_LIMIT (32u * 1024u * 1024u)
#define R3_ADAPTER_COMPILER_MAX_COMPONENTS 64u
#define R3_ADAPTER_COMPILER_MAX_PINS 256u
#define R3_ADAPTER_NM_PER_MM INT64_C(1000000)
#define R3_ADAPTER_COMPILER_MIN_WIDTH_NM INT64_C(20000000)
#define R3_ADAPTER_COMPILER_MAX_WIDTH_NM INT64_C(300000000)
#define R3_ADAPTER_COMPILER_MIN_HEIGHT_NM INT64_C(15000000)
#define R3_ADAPTER_COMPILER_MAX_HEIGHT_NM INT64_C(300000000)

typedef struct AdapterBuffer {
  char *data;
  size_t length;
  size_t capacity;
  bool failed;
} AdapterBuffer;

typedef struct AdapterComponent {
  const CopperIntentComponent *intent;
  const CopperIntentResolvedComponent *resolved;

  /* Optional supplier overlay; never owns engineering identity. */
  const JlcPart *supplier_part;
  bool supplier_identity_conflict;
} AdapterComponent;

static void adapter_buffer_reserve(AdapterBuffer *buffer, size_t extra) {
  if (buffer == NULL || buffer->failed ||
      extra > SIZE_MAX - buffer->length - 1u) {
    if (buffer != NULL)
      buffer->failed = true;
    return;
  }
  size_t required = buffer->length + extra + 1u;
  if (required <= buffer->capacity)
    return;
  size_t capacity = buffer->capacity != 0u ? buffer->capacity : 1024u;
  while (capacity < required) {
    if (capacity > SIZE_MAX / 2u) {
      capacity = required;
      break;
    }
    capacity *= 2u;
  }
  char *next = (char *)realloc(buffer->data, capacity);
  if (next == NULL) {
    buffer->failed = true;
    return;
  }
  buffer->data = next;
  buffer->capacity = capacity;
}

static void adapter_buffer_append_n(AdapterBuffer *buffer, const char *text,
                                    size_t length) {
  if (buffer == NULL || text == NULL || buffer->failed)
    return;
  adapter_buffer_reserve(buffer, length);
  if (buffer->failed)
    return;
  memcpy(buffer->data + buffer->length, text, length);
  buffer->length += length;
  buffer->data[buffer->length] = '\0';
}

static void adapter_buffer_append(AdapterBuffer *buffer, const char *text) {
  if (text != NULL)
    adapter_buffer_append_n(buffer, text, strlen(text));
}

static void adapter_buffer_format(AdapterBuffer *buffer, const char *format,
                                  ...) {
  va_list args;
  va_list copy;
  int required;
  if (buffer == NULL || format == NULL || buffer->failed)
    return;
  va_start(args, format);
  va_copy(copy, args);
  required = vsnprintf(NULL, 0u, format, copy);
  va_end(copy);
  if (required < 0) {
    buffer->failed = true;
    va_end(args);
    return;
  }
  adapter_buffer_reserve(buffer, (size_t)required);
  if (!buffer->failed) {
    int written = vsnprintf(buffer->data + buffer->length,
                            buffer->capacity - buffer->length, format, args);
    if (written != required) {
      buffer->failed = true;
    } else {
      buffer->length += (size_t)written;
    }
  }
  va_end(args);
}

static void adapter_buffer_json_string(AdapterBuffer *buffer,
                                       const char *text) {
  if (text == NULL) {
    adapter_buffer_append(buffer, "null");
    return;
  }
  adapter_buffer_append(buffer, "\"");
  for (const unsigned char *p = (const unsigned char *)text; *p != 0u; ++p) {
    char escaped[7];
    switch (*p) {
    case '"':
      adapter_buffer_append(buffer, "\\\"");
      break;
    case '\\':
      adapter_buffer_append(buffer, "\\\\");
      break;
    case '\b':
      adapter_buffer_append(buffer, "\\b");
      break;
    case '\f':
      adapter_buffer_append(buffer, "\\f");
      break;
    case '\n':
      adapter_buffer_append(buffer, "\\n");
      break;
    case '\r':
      adapter_buffer_append(buffer, "\\r");
      break;
    case '\t':
      adapter_buffer_append(buffer, "\\t");
      break;
    default:
      if (*p < 0x20u) {
        (void)snprintf(escaped, sizeof(escaped), "\\u%04x", (unsigned)*p);
        adapter_buffer_append(buffer, escaped);
      } else {
        char byte[2] = {(char)*p, '\0'};
        adapter_buffer_append(buffer, byte);
      }
      break;
    }
  }
  adapter_buffer_append(buffer, "\"");
}

static bool adapter_buffer_copy_to_arena(Arena *arena,
                                         const AdapterBuffer *buffer,
                                         const char **out_text) {
  if (out_text != NULL)
    *out_text = NULL;
  if (arena == NULL || buffer == NULL || buffer->failed || out_text == NULL ||
      buffer->data == NULL)
    return false;
  char *copy = (char *)arena_alloc(arena, buffer->length + 1u);
  if (copy == NULL)
    return false;
  memcpy(copy, buffer->data, buffer->length);
  copy[buffer->length] = '\0';
  *out_text = copy;
  return true;
}

static char *adapter_arena_copy(Arena *arena, const char *text) {
  if (arena == NULL || text == NULL)
    return NULL;
  size_t length = strlen(text);
  char *copy = (char *)arena_alloc(arena, length + 1u);
  if (copy != NULL)
    memcpy(copy, text, length + 1u);
  return copy;
}

static void digest_hex(const void *data, size_t length, char out[65]) {
  static const char digits[] = "0123456789abcdef";
  unsigned char digest[32];
  fs_sha256_digest(data, length, digest);
  for (size_t i = 0u; i < sizeof(digest); ++i) {
    out[i * 2u] = digits[digest[i] >> 4u];
    out[i * 2u + 1u] = digits[digest[i] & 0x0fu];
  }
  out[64] = '\0';
}

static bool text_equal(const char *left, const char *right) {
  return left != NULL && right != NULL && strcmp(left, right) == 0;
}

static bool text_nonempty(const char *text) {
  return text != NULL && text[0] != '\0';
}

static const JlcPart *
find_supplier_part_by_id(const CopperR3KicadAdapterOptions *options,
                         const PartRecord *part, size_t *out_match_count) {
  const JlcPart *found = NULL;

  if (out_match_count != NULL)
    *out_match_count = 0u;

  if (options == NULL || part == NULL || out_match_count == NULL ||
      !text_nonempty(part->id) || options->jlc_catalogue_count == 0u ||
      options->jlc_catalogues == NULL)
    return NULL;

  for (size_t i = 0u; i < options->jlc_catalogue_count; ++i) {
    const JlcCatalogue *catalogue = options->jlc_catalogues[i];

    if (catalogue == NULL)
      continue;

    const JlcPart *candidate = jlc_catalogue_find_part_id(catalogue, part->id);

    if (candidate != NULL) {
      ++(*out_match_count);
      found = candidate;
    }
  }

  return found;
}

static bool supplier_identity_matches_part(const JlcPart *supplier,
                                           const PartRecord *part) {
  if (supplier == NULL || part == NULL)
    return false;

  /*
   * Exact matching only. A supplier listing is accepted only when its
   * engineering part ID, manufacturer, MPN and footprint agree.
   */
  return text_nonempty(part->id) && text_equal(supplier->part_id, part->id) &&
         text_nonempty(part->manufacturer) &&
         text_equal(supplier->manufacturer, part->manufacturer) &&
         text_nonempty(part->mpn) && text_equal(supplier->mpn, part->mpn) &&
         text_nonempty(part->footprint_id) &&
         text_equal(supplier->footprint_id, part->footprint_id);
}

static bool source_is_verified(const PartSource *source) {
  return source != NULL && source->status == PART_SOURCE_VERIFIED &&
         text_nonempty(source->url) && text_nonempty(source->document) &&
         text_nonempty(source->verified_by) &&
         text_nonempty(source->verified_on);
}

static CopperR3KicadAdapterStatus
adapter_fail(CopperR3KicadAdapterResult *out, CopperR3KicadAdapterStatus status,
             const char *message) {
  if (out != NULL) {
    out->status = status;
    out->message = message;
  }
  return status;
}

static bool add_issue(Arena *arena, CopperR3KicadAdapterResult *out,
                      CopperR3KicadAdapterIssueSeverity severity,
                      const char *code, const char *reference,
                      const char *message) {
  CopperR3KicadAdapterIssue *issue;
  const char *owned_code;
  const char *owned_reference = NULL;
  const char *owned_message;
  if (arena == NULL || out == NULL || out->issues == NULL ||
      out->issue_count >= out->issue_capacity) {
    if (out != NULL)
      out->status = COPPER_R3_KICAD_ADAPTER_ERR_MEMORY;
    return false;
  }
  owned_code = adapter_arena_copy(arena, code);
  if (reference != NULL)
    owned_reference = adapter_arena_copy(arena, reference);
  owned_message = adapter_arena_copy(arena, message);
  if (owned_code == NULL || owned_message == NULL ||
      (reference != NULL && owned_reference == NULL)) {
    out->status = COPPER_R3_KICAD_ADAPTER_ERR_MEMORY;
    return false;
  }
  issue = &out->issues[out->issue_count++];
  issue->severity = severity;
  issue->code = owned_code;
  issue->reference = owned_reference;
  issue->message = owned_message;
  return true;
}

static bool add_supplier_match(Arena *arena, CopperR3KicadAdapterResult *out,
                               const char *reference, const PartRecord *part,
                               const JlcPart *supplier) {
  CopperR3KicadAdapterSupplierMatch *entry;
  if (arena == NULL || out == NULL || out->supplier_matches == NULL ||
      out->supplier_match_count >= out->supplier_match_capacity ||
      part == NULL || supplier == NULL) {
    if (out != NULL)
      out->status = COPPER_R3_KICAD_ADAPTER_ERR_MEMORY;
    return false;
  }
  entry = &out->supplier_matches[out->supplier_match_count++];
  entry->reference = reference ? adapter_arena_copy(arena, reference) : NULL;
  entry->part_id = part->id ? adapter_arena_copy(arena, part->id) : NULL;
  entry->lcsc_id =
      supplier->lcsc_id ? adapter_arena_copy(arena, supplier->lcsc_id) : NULL;
  entry->mpn = supplier->mpn ? adapter_arena_copy(arena, supplier->mpn) : NULL;
  entry->manufacturer = supplier->manufacturer
                            ? adapter_arena_copy(arena, supplier->manufacturer)
                            : NULL;
  entry->availability_stale = supplier->availability_stale;
  if ((reference != NULL && entry->reference == NULL) ||
      (part->id != NULL && entry->part_id == NULL) ||
      (supplier->lcsc_id != NULL && entry->lcsc_id == NULL) ||
      (supplier->mpn != NULL && entry->mpn == NULL) ||
      (supplier->manufacturer != NULL && entry->manufacturer == NULL)) {
    out->status = COPPER_R3_KICAD_ADAPTER_ERR_MEMORY;
    return false;
  }
  return true;
}

static bool project_name_make(const CopperDesignIntent *design,
                              const char *source_hash, char out[65]) {
  const char *source =
      text_nonempty(design->design_id) ? design->design_id : design->name;
  /* A valid R3 electrical design does not have to carry presentation
   * metadata. When both optional identity fields are absent, derive a stable
   * folder name from the exact source document digest. The original R3 JSON
   * is preserved unchanged alongside the generated candidate. */
  if (!text_nonempty(source)) {
    if (!text_nonempty(source_hash) || strlen(source_hash) < 16u)
      return false;
    int written = snprintf(out, 65u, "Copper_%.16s", source_hash);
    return written == 23;
  }
  size_t written = 0u;
  for (const unsigned char *p = (const unsigned char *)source; *p != 0u; ++p) {
    bool valid = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                 (*p >= '0' && *p <= '9') || *p == '_' || *p == '-';
    if (written >= 64u)
      return false;
    out[written++] = valid ? (char)*p : '_';
  }
  if (written == 0u)
    return false;
  if (!((out[0] >= 'A' && out[0] <= 'Z') || (out[0] >= 'a' && out[0] <= 'z'))) {
    if (written > 56u)
      return false;
    memmove(out + 7u, out, written);
    memcpy(out, "Copper_", 7u);
    written += 7u;
  }
  out[written] = '\0';
  return true;
}

static int component_compare(const void *left, const void *right) {
  const AdapterComponent *a = (const AdapterComponent *)left;
  const AdapterComponent *b = (const AdapterComponent *)right;
  return strcmp(a->intent->reference, b->intent->reference);
}

static int pin_map_compare(const void *left, const void *right) {
  const PartPinMap *const *a = (const PartPinMap *const *)left;
  const PartPinMap *const *b = (const PartPinMap *const *)right;
  return strcmp((*a)->symbol_pin, (*b)->symbol_pin);
}

static bool compiler_reference_valid(const char *reference) {
  if (!text_nonempty(reference) || strlen(reference) > 96u)
    return false;
  for (const unsigned char *p = (const unsigned char *)reference; *p != 0u;
       ++p) {
    if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')))
      return false;
  }
  return true;
}

static const CopperIntentConnection *
find_connection(const CopperDesignIntent *design, const char *reference,
                const char *pin, size_t *matches) {
  const CopperIntentConnection *found = NULL;
  *matches = 0u;
  for (size_t i = 0u; i < design->connection_count; ++i) {
    const CopperIntentConnection *connection = &design->connections[i];
    if (text_equal(connection->reference, reference) &&
        text_equal(connection->pin, pin)) {
      ++*matches;
      found = connection;
    }
  }
  return found;
}

static size_t find_no_connect_count(const CopperDesignIntent *design,
                                    const char *reference, const char *pin) {
  size_t count = 0u;
  for (size_t i = 0u; i < design->no_connect_count; ++i) {
    const CopperIntentNoConnect *no_connect = &design->no_connects[i];
    if (text_equal(no_connect->reference, reference) &&
        text_equal(no_connect->pin, pin))
      ++count;
  }
  return count;
}

static const PartPinMap *find_part_pin_map(const PartRecord *part,
                                           const char *symbol_pin) {
  const PartPinMap *found = NULL;
  size_t matches = 0u;
  if (part == NULL || symbol_pin == NULL)
    return NULL;
  for (size_t i = 0u; i < part->pin_count; ++i) {
    if (text_equal(part->pins[i].symbol_pin, symbol_pin)) {
      found = &part->pins[i];
      ++matches;
    }
  }
  return matches == 1u ? found : NULL;
}

static size_t
effective_symbol_pin_matches(const KicadPartAssetResolution *assets,
                             const char *number,
                             const KicadSymbolPin **out_pin) {
  size_t matches = 0u;
  if (out_pin != NULL)
    *out_pin = NULL;
  if (assets == NULL || number == NULL)
    return 0u;
  for (size_t i = 0u; i < assets->effective_symbol_pin_count; ++i) {
    const KicadSymbolPin *pin = &assets->effective_symbol_pins[i];
    if (text_equal(pin->number, number)) {
      ++matches;
      if (out_pin != NULL)
        *out_pin = pin;
    }
  }
  return matches;
}

static size_t footprint_pad_matches(const KicadFootprintAsset *footprint,
                                    const char *number) {
  size_t matches = 0u;
  if (footprint == NULL || number == NULL)
    return 0u;
  for (size_t i = 0u; i < footprint->pad_count; ++i)
    if (text_equal(footprint->pads[i].number, number))
      ++matches;
  return matches;
}

static bool
validate_component_asset_boundary(const CopperIntentComponent *component,
                                  const CopperIntentResolvedComponent *resolved,
                                  const PartRecord *part) {
  if (component == NULL || resolved == NULL || part == NULL ||
      !resolved->assets_checked || !resolved->assets_resolved ||
      resolved->asset_status != KICAD_ASSET_OK ||
      resolved->assets.symbol_status != KICAD_ASSET_OK ||
      resolved->assets.footprint_status != KICAD_ASSET_OK ||
      resolved->assets.mapping_status != KICAD_ASSET_OK ||
      resolved->assets.pin_map_resolution != KICAD_PIN_MAP_EXPLICIT_VALID ||
      !resolved->assets.explicit_mapping_valid ||
      !resolved->assets.symbol_found || !resolved->assets.footprint_found ||
      !resolved->assets.effective_symbol_pin_inventory_complete ||
      resolved->assets.symbol == NULL || resolved->assets.footprint == NULL ||
      (resolved->assets.effective_symbol_pin_count != 0u &&
       resolved->assets.effective_symbol_pins == NULL) ||
      (resolved->assets.footprint->pad_count != 0u &&
       resolved->assets.footprint->pads == NULL) ||
      !text_nonempty(part->symbol_id) || !text_nonempty(part->footprint_id) ||
      !text_equal(resolved->assets.effective_symbol_id, part->symbol_id) ||
      !text_equal(resolved->assets.effective_footprint_id, part->footprint_id))
    return false;

  /* compiler-v1 reads the top-level symbol entry directly. It does not yet
   * expand derived symbols or instantiate additional units/body styles. */
  if (text_nonempty(resolved->assets.symbol->extends) ||
      resolved->assets.symbol->pins_inherited)
    return false;

  if (part->pin_count == 0u || part->pin_count > R3_ADAPTER_COMPILER_MAX_PINS ||
      part->pins == NULL ||
      resolved->assets.unique_symbol_pin_count != part->pin_count ||
      resolved->assets.effective_symbol_pin_count != part->pin_count ||
      resolved->assets.footprint->pad_count != part->pin_count)
    return false;

  for (size_t i = 0u; i < resolved->assets.effective_symbol_pin_count; ++i) {
    const KicadSymbolPin *pin = &resolved->assets.effective_symbol_pins[i];
    if (pin->unit > 1u || pin->body_style > 1u)
      return false;
  }

  for (size_t i = 0u; i < part->pin_count; ++i) {
    const PartPinMap *mapping = &part->pins[i];
    const KicadSymbolPin *symbol_pin = NULL;
    if (!text_nonempty(mapping->symbol_pin) ||
        !text_nonempty(mapping->footprint_pad) ||
        (mapping->has_symbol_unit && mapping->symbol_unit > 1u) ||
        (mapping->has_body_style && mapping->body_style > 1u) ||
        effective_symbol_pin_matches(&resolved->assets, mapping->symbol_pin,
                                     &symbol_pin) != 1u ||
        footprint_pad_matches(resolved->assets.footprint,
                              mapping->footprint_pad) != 1u)
      return false;
    if (mapping->has_symbol_unit && mapping->symbol_unit != symbol_pin->unit)
      return false;
    if (mapping->has_body_style &&
        mapping->body_style != symbol_pin->body_style)
      return false;
    for (size_t j = 0u; j < i; ++j) {
      if (text_equal(part->pins[j].symbol_pin, mapping->symbol_pin) ||
          text_equal(part->pins[j].footprint_pad, mapping->footprint_pad))
        return false;
    }
  }
  return true;
}

static bool optional_text_equal(const char *left, const char *right) {
  if (left == NULL || right == NULL)
    return left == right;
  return strcmp(left, right) == 0;
}

static bool dfm_equal(const CopperIntentDfm *a, const CopperIntentDfm *b) {
  return a != NULL && b != NULL &&
         optional_text_equal(a->profile_id, b->profile_id) &&
         optional_text_equal(a->fabricator, b->fabricator) &&
         optional_text_equal(a->board_type, b->board_type) &&
         optional_text_equal(a->material, b->material) &&
         a->layer_count == b->layer_count &&
         a->copper_oz_x10 == b->copper_oz_x10 &&
         a->board_thickness_nm == b->board_thickness_nm &&
         a->preferred_track_width_nm == b->preferred_track_width_nm &&
         a->preferred_clearance_nm == b->preferred_clearance_nm &&
         a->preferred_via_diameter_nm == b->preferred_via_diameter_nm &&
         a->preferred_via_drill_nm == b->preferred_via_drill_nm &&
         a->min_board_dimension_nm == b->min_board_dimension_nm &&
         a->min_board_thickness_nm == b->min_board_thickness_nm &&
         a->max_board_thickness_nm == b->max_board_thickness_nm &&
         optional_text_equal(a->edge_type, b->edge_type) &&
         optional_text_equal(a->soldermask_color, b->soldermask_color) &&
         optional_text_equal(a->mask_color_class, b->mask_color_class) &&
         a->profile_capabilities_applicable ==
             b->profile_capabilities_applicable &&
         a->fabrication_rules_applied == b->fabrication_rules_applied &&
         a->check_same_net_clearance == b->check_same_net_clearance &&
         a->min_track_width_nm == b->min_track_width_nm &&
         a->min_clearance_nm == b->min_clearance_nm &&
         a->min_drill_nm == b->min_drill_nm &&
         a->min_via_diameter_nm == b->min_via_diameter_nm &&
         a->min_via_drill_nm == b->min_via_drill_nm &&
         a->min_pth_annular_ring_nm == b->min_pth_annular_ring_nm &&
         a->min_via_annular_ring_nm == b->min_via_annular_ring_nm &&
         a->min_npth_drill_nm == b->min_npth_drill_nm &&
         a->min_hole_to_hole_via_nm == b->min_hole_to_hole_via_nm &&
         a->min_hole_to_hole_pad_nm == b->min_hole_to_hole_pad_nm &&
         a->min_smd_pad_size_nm == b->min_smd_pad_size_nm &&
         a->min_pad_to_pad_diffnet_nm == b->min_pad_to_pad_diffnet_nm &&
         a->min_pad_to_track_nm == b->min_pad_to_track_nm &&
         a->min_viahole_to_track_nm == b->min_viahole_to_track_nm &&
         a->min_pth_to_track_nm == b->min_pth_to_track_nm &&
         a->min_npth_to_track_nm == b->min_npth_to_track_nm &&
         a->min_plated_slot_width_nm == b->min_plated_slot_width_nm &&
         a->min_unplated_slot_width_nm == b->min_unplated_slot_width_nm &&
         a->min_mask_opening_to_trace_nm == b->min_mask_opening_to_trace_nm &&
         a->min_copper_to_edge_nm == b->min_copper_to_edge_nm &&
         a->min_soldermask_bridge_nm == b->min_soldermask_bridge_nm &&
         a->min_silkscreen_line_nm == b->min_silkscreen_line_nm &&
         a->min_silkscreen_text_height_nm == b->min_silkscreen_text_height_nm &&
         a->min_silkscreen_to_pad_nm == b->min_silkscreen_to_pad_nm &&
         a->recommended_npth_pad_ring_nm == b->recommended_npth_pad_ring_nm &&
         a->source == b->source && a->defaulted_fields == b->defaulted_fields &&
         optional_text_equal(a->source_url, b->source_url) &&
         optional_text_equal(a->retrieved, b->retrieved);
}

static bool dfm_has_unemitted_fields(const CopperDesignIntent *design) {
  CopperIntentDfm projection = {0};
  if (design == NULL)
    return true;
  /* R4.2 maps only constraints with a direct KiCad DRC equivalent. Keep all
   * other manufacturer/process constraints explicitly unresolved. */
  projection.layer_count = design->dfm.layer_count;
  projection.preferred_track_width_nm = design->dfm.preferred_track_width_nm;
  projection.preferred_clearance_nm = design->dfm.preferred_clearance_nm;
  projection.min_track_width_nm = design->dfm.min_track_width_nm;
  projection.min_clearance_nm = design->dfm.min_clearance_nm;
  projection.min_via_diameter_nm = design->dfm.min_via_diameter_nm;
  projection.min_via_annular_ring_nm = design->dfm.min_via_annular_ring_nm;
  projection.min_copper_to_edge_nm = design->dfm.min_copper_to_edge_nm;
  projection.min_silkscreen_text_height_nm =
      design->dfm.min_silkscreen_text_height_nm;
  projection.min_silkscreen_to_pad_nm = design->dfm.min_silkscreen_to_pad_nm;
  projection.min_silkscreen_line_nm = design->dfm.min_silkscreen_line_nm;
  return !dfm_equal(&design->dfm, &projection);
}

static bool compare_source_r3(Arena *arena, const CopperR3Intent *intent,
                              const char *source_json, size_t source_length) {
  CopperR3Intent parsed;
  CopperR3Error error;
  if (copper_r3_parse(arena, source_json, source_length, &parsed, &error) !=
      COPPER_R3_OK)
    return false;
  if (parsed.schema_version != intent->schema_version ||
      !optional_text_equal(parsed.source_language, intent->source_language) ||
      !optional_text_equal(parsed.original_request, intent->original_request) ||
      parsed.extraction_complete != intent->extraction_complete ||
      parsed.user_requested_autonomous_completion !=
          intent->user_requested_autonomous_completion ||
      parsed.requirement_count != intent->requirement_count ||
      parsed.assumption_count != intent->assumption_count ||
      parsed.constraint_count != intent->constraint_count ||
      parsed.clarification_count != intent->clarification_count ||
      parsed.has_design != intent->has_design)
    return false;

  for (size_t i = 0u; i < parsed.requirement_count; ++i) {
    const CopperR3Requirement *a = &parsed.requirements[i];
    const CopperR3Requirement *b = &intent->requirements[i];
    if (!optional_text_equal(a->id, b->id) ||
        !optional_text_equal(a->quantity_text, b->quantity_text) ||
        !optional_text_equal(a->subject_kind, b->subject_kind) ||
        !optional_text_equal(a->subject, b->subject) ||
        !optional_text_equal(a->condition, b->condition) ||
        !optional_text_equal(a->check_text, b->check_text) ||
        !optional_text_equal(a->unit, b->unit) ||
        !optional_text_equal(a->canonical_unit, b->canonical_unit) ||
        a->quantity != b->quantity || a->check != b->check ||
        a->has_minimum != b->has_minimum || a->has_maximum != b->has_maximum ||
        a->minimum != b->minimum || a->maximum != b->maximum ||
        a->has_frequency_hz != b->has_frequency_hz ||
        a->frequency_hz != b->frequency_hz ||
        a->has_time_step_s != b->has_time_step_s ||
        a->time_step_s != b->time_step_s ||
        a->has_stop_time_s != b->has_stop_time_s ||
        a->stop_time_s != b->stop_time_s ||
        !optional_text_equal(a->source_text, b->source_text) ||
        !optional_text_equal(a->source_language, b->source_language))
      return false;
  }
  for (size_t i = 0u; i < parsed.assumption_count; ++i) {
    const CopperR3Assumption *a = &parsed.assumptions[i];
    const CopperR3Assumption *b = &intent->assumptions[i];
    if (!optional_text_equal(a->id, b->id) ||
        !optional_text_equal(a->statement, b->statement) ||
        !optional_text_equal(a->value, b->value) ||
        !optional_text_equal(a->unit, b->unit) ||
        !optional_text_equal(a->rationale, b->rationale) ||
        !optional_text_equal(a->source_text, b->source_text) ||
        !optional_text_equal(a->source_language, b->source_language) ||
        a->required_to_proceed != b->required_to_proceed)
      return false;
    /* `state` is intentionally not compared: trusted UI decisions are applied
     * in memory and replayed from Design State after parsing the source
     * bytes.
     */
  }
  for (size_t i = 0u; i < parsed.constraint_count; ++i) {
    const CopperR3Constraint *a = &parsed.constraints[i];
    const CopperR3Constraint *b = &intent->constraints[i];
    if (!optional_text_equal(a->id, b->id) ||
        !optional_text_equal(a->kind, b->kind) ||
        !optional_text_equal(a->subject, b->subject) ||
        !optional_text_equal(a->value, b->value) ||
        !optional_text_equal(a->unit, b->unit) ||
        !optional_text_equal(a->canonical_unit, b->canonical_unit) ||
        !optional_text_equal(a->source_text, b->source_text) ||
        a->mandatory != b->mandatory ||
        a->has_canonical_value != b->has_canonical_value ||
        a->canonical_value != b->canonical_value)
      return false;
  }
  for (size_t i = 0u; i < parsed.clarification_count; ++i) {
    const CopperR3Clarification *a = &parsed.clarifications[i];
    const CopperR3Clarification *b = &intent->clarifications[i];
    if (!optional_text_equal(a->id, b->id) ||
        !optional_text_equal(a->question, b->question) ||
        !optional_text_equal(a->reason, b->reason) ||
        !optional_text_equal(a->blocking_requirement_id,
                             b->blocking_requirement_id) ||
        a->blocking != b->blocking)
      return false;
    /* `resolved` and `resolution` are trusted application decisions. */
  }

  if (!intent->has_design)
    return true;
  const CopperDesignIntent *a = &parsed.design;
  const CopperDesignIntent *b = &intent->design;
  if (a->schema_version != b->schema_version ||
      !optional_text_equal(a->design_id, b->design_id) ||
      !optional_text_equal(a->name, b->name) ||
      !optional_text_equal(a->description, b->description) ||
      a->component_count != b->component_count ||
      a->net_count != b->net_count ||
      a->connection_count != b->connection_count ||
      a->no_connect_count != b->no_connect_count ||
      a->requirement_count != b->requirement_count ||
      a->dfm_was_supplied != b->dfm_was_supplied ||
      a->complete != b->complete || !dfm_equal(&a->dfm, &b->dfm))
    return false;

  for (size_t i = 0u; i < a->component_count; ++i) {
    const CopperIntentComponent *ca = &a->components[i];
    const CopperIntentComponent *cb = &b->components[i];
    if (!optional_text_equal(ca->reference, cb->reference) ||
        !optional_text_equal(ca->uuid, cb->uuid) ||
        !optional_text_equal(ca->value, cb->value) ||
        !optional_text_equal(ca->part_id, cb->part_id) ||
        !optional_text_equal(ca->kind, cb->kind) ||
        !optional_text_equal(ca->manufacturer, cb->manufacturer) ||
        !optional_text_equal(ca->mpn, cb->mpn) ||
        !optional_text_equal(ca->package, cb->package) ||
        !optional_text_equal(ca->symbol_id, cb->symbol_id) ||
        !optional_text_equal(ca->footprint_id, cb->footprint_id) ||
        !optional_text_equal(ca->model_id, cb->model_id) ||
        !optional_text_equal(ca->description, cb->description) ||
        !optional_text_equal(ca->search_text, cb->search_text) ||
        ca->rating_constraint_count != cb->rating_constraint_count ||
        ca->require_verified_identity != cb->require_verified_identity)
      return false;
    for (size_t ri = 0u; ri < ca->rating_constraint_count; ++ri) {
      const CopperIntentRatingConstraint *ra = &ca->rating_constraints[ri];
      const CopperIntentRatingConstraint *rb = &cb->rating_constraints[ri];
      if (ra->name != rb->name || ra->bound != rb->bound ||
          ra->unit != rb->unit || ra->minimum_value != rb->minimum_value ||
          ra->maximum_value != rb->maximum_value ||
          ra->required != rb->required)
        return false;
    }
  }
  for (size_t i = 0u; i < a->net_count; ++i) {
    const CopperIntentNet *na = &a->nets[i];
    const CopperIntentNet *nb = &b->nets[i];
    if (!optional_text_equal(na->name, nb->name) ||
        !optional_text_equal(na->code, nb->code) ||
        !optional_text_equal(na->net_class, nb->net_class) ||
        !optional_text_equal(na->purpose, nb->purpose) ||
        na->has_source != nb->has_source ||
        !optional_text_equal(na->source_kind, nb->source_kind) ||
        !optional_text_equal(na->source_reference, nb->source_reference) ||
        !optional_text_equal(na->source_pin, nb->source_pin) ||
        !optional_text_equal(na->source_description, nb->source_description))
      return false;
    /* User confirmation is a trusted application decision, not source JSON.
     */
  }
  for (size_t i = 0u; i < a->connection_count; ++i) {
    if (!optional_text_equal(a->connections[i].reference,
                             b->connections[i].reference) ||
        !optional_text_equal(a->connections[i].pin, b->connections[i].pin) ||
        !optional_text_equal(a->connections[i].net, b->connections[i].net))
      return false;
  }
  for (size_t i = 0u; i < a->no_connect_count; ++i) {
    if (!optional_text_equal(a->no_connects[i].reference,
                             b->no_connects[i].reference) ||
        !optional_text_equal(a->no_connects[i].pin, b->no_connects[i].pin))
      return false;
  }
  for (size_t i = 0u; i < a->requirement_count; ++i) {
    const CopperIntentRequirement *ra = &a->requirements[i];
    const CopperIntentRequirement *rb = &b->requirements[i];
    if (!optional_text_equal(ra->type, rb->type) ||
        !optional_text_equal(ra->name, rb->name) ||
        !optional_text_equal(ra->net, rb->net) ||
        !optional_text_equal(ra->target, rb->target) ||
        !optional_text_equal(ra->unit, rb->unit) ||
        !optional_text_equal(ra->tolerance, rb->tolerance) ||
        !optional_text_equal(ra->description, rb->description))
      return false;
  }
  return true;
}

static bool pipeline_design_matches_r3(const CopperR3Intent *r3_intent,
                                       const CopperDesignIntent *resolved) {
  const CopperDesignIntent *source;
  if (r3_intent == NULL || resolved == NULL || !r3_intent->has_design)
    return false;
  source = &r3_intent->design;
  if (source->schema_version != resolved->schema_version ||
      !optional_text_equal(source->design_id, resolved->design_id) ||
      !optional_text_equal(source->name, resolved->name) ||
      !optional_text_equal(source->description, resolved->description) ||
      source->component_count != resolved->component_count ||
      source->net_count != resolved->net_count ||
      source->connection_count != resolved->connection_count ||
      source->no_connect_count != resolved->no_connect_count ||
      source->requirement_count != resolved->requirement_count ||
      (source->component_count != 0u &&
       (source->components == NULL || resolved->components == NULL)) ||
      (source->net_count != 0u &&
       (source->nets == NULL || resolved->nets == NULL)) ||
      (source->connection_count != 0u &&
       (source->connections == NULL || resolved->connections == NULL)) ||
      (source->no_connect_count != 0u &&
       (source->no_connects == NULL || resolved->no_connects == NULL)) ||
      (source->requirement_count != 0u &&
       (source->requirements == NULL || resolved->requirements == NULL)))
    return false;

  for (size_t i = 0u; i < source->component_count; ++i) {
    const CopperIntentComponent *a = &source->components[i];
    const CopperIntentComponent *b = &resolved->components[i];
    if (!optional_text_equal(a->reference, b->reference) ||
        !optional_text_equal(a->uuid, b->uuid) ||
        !optional_text_equal(a->value, b->value) ||
        !optional_text_equal(a->part_id, b->part_id) ||
        !optional_text_equal(a->kind, b->kind) ||
        !optional_text_equal(a->manufacturer, b->manufacturer) ||
        !optional_text_equal(a->mpn, b->mpn) ||
        !optional_text_equal(a->package, b->package) ||
        !optional_text_equal(a->symbol_id, b->symbol_id) ||
        !optional_text_equal(a->footprint_id, b->footprint_id) ||
        !optional_text_equal(a->model_id, b->model_id) ||
        !optional_text_equal(a->description, b->description) ||
        !optional_text_equal(a->search_text, b->search_text) ||
        a->rating_constraint_count != b->rating_constraint_count ||
        a->require_verified_identity != b->require_verified_identity ||
        (a->rating_constraint_count != 0u &&
         (a->rating_constraints == NULL || b->rating_constraints == NULL)))
      return false;
    for (size_t ri = 0u; ri < a->rating_constraint_count; ++ri) {
      const CopperIntentRatingConstraint *ra = &a->rating_constraints[ri];
      const CopperIntentRatingConstraint *rb = &b->rating_constraints[ri];
      if (ra->name != rb->name || ra->bound != rb->bound ||
          ra->unit != rb->unit || ra->minimum_value != rb->minimum_value ||
          ra->maximum_value != rb->maximum_value ||
          ra->required != rb->required)
        return false;
    }
  }
  for (size_t i = 0u; i < source->net_count; ++i) {
    const CopperIntentNet *a = &source->nets[i];
    const CopperIntentNet *b = &resolved->nets[i];
    bool net_class_matches = optional_text_equal(a->net_class, b->net_class);
    if (!net_class_matches && a->net_class == NULL) {
      for (size_t ci = 0u; ci < r3_intent->constraint_count; ++ci) {
        const CopperR3Constraint *constraint = &r3_intent->constraints[ci];
        if (text_equal(constraint->kind, "net_class") &&
            text_equal(constraint->subject, a->name) &&
            text_equal(constraint->value, b->net_class)) {
          net_class_matches = true;
          break;
        }
      }
    }
    if (!net_class_matches || !optional_text_equal(a->name, b->name) ||
        !optional_text_equal(a->code, b->code) ||
        !optional_text_equal(a->purpose, b->purpose) ||
        a->has_source != b->has_source ||
        !optional_text_equal(a->source_kind, b->source_kind) ||
        !optional_text_equal(a->source_reference, b->source_reference) ||
        !optional_text_equal(a->source_pin, b->source_pin) ||
        !optional_text_equal(a->source_description, b->source_description))
      return false;
    /* `source_user_confirmed` is restored from trusted application state. */
  }
  for (size_t i = 0u; i < source->connection_count; ++i) {
    if (!optional_text_equal(source->connections[i].reference,
                             resolved->connections[i].reference) ||
        !optional_text_equal(source->connections[i].pin,
                             resolved->connections[i].pin) ||
        !optional_text_equal(source->connections[i].net,
                             resolved->connections[i].net))
      return false;
  }
  for (size_t i = 0u; i < source->no_connect_count; ++i) {
    if (!optional_text_equal(source->no_connects[i].reference,
                             resolved->no_connects[i].reference) ||
        !optional_text_equal(source->no_connects[i].pin,
                             resolved->no_connects[i].pin))
      return false;
  }
  for (size_t i = 0u; i < source->requirement_count; ++i) {
    const CopperIntentRequirement *a = &source->requirements[i];
    const CopperIntentRequirement *b = &resolved->requirements[i];
    if (!optional_text_equal(a->type, b->type) ||
        !optional_text_equal(a->name, b->name) ||
        !optional_text_equal(a->net, b->net) ||
        !optional_text_equal(a->target, b->target) ||
        !optional_text_equal(a->unit, b->unit) ||
        !optional_text_equal(a->tolerance, b->tolerance) ||
        !optional_text_equal(a->description, b->description))
      return false;
  }
  return true;
}

static bool append_board_dimension_mm(AdapterBuffer *buffer, int64_t nm) {
  if (nm < 0)
    return false;
  int64_t whole = nm / R3_ADAPTER_NM_PER_MM;
  int64_t fraction = nm % R3_ADAPTER_NM_PER_MM;
  adapter_buffer_format(buffer, "%" PRId64 ".%06" PRId64, whole, fraction);
  return !buffer->failed;
}

static size_t adapter_count_net_classes(const CopperDesignIntent *design);
static size_t adapter_count_board_rules(const CopperDesignIntent *design);
static size_t adapter_count_net_assignments(const CopperDesignIntent *design);
static bool
adapter_netclass_dimensions_provisional(const CopperDesignIntent *design);

static bool append_compile_intent_json(
    Arena *arena, const CopperR3Intent *r3_intent,
    const CopperR3PipelineResult *r3_result, const CopperDesignIntent *design,
    const CopperIntentResolution *resolution,
    const CopperR3KicadAdapterOptions *options, CopperR3KicadAdapterResult *out,
    const char *project_name, const char **out_json, size_t *out_length,
    bool *out_memory_failure) {
  AdapterBuffer buffer = {0};
  AdapterComponent *components = NULL;
  size_t net_capacity = 0u;
  size_t *net_counts = NULL;
  const char **net_names = NULL;
  size_t net_count = 0u;

  if (out_json != NULL)
    *out_json = NULL;
  if (out_length != NULL)
    *out_length = 0u;
  if (out_memory_failure != NULL)
    *out_memory_failure = false;
  if (design->component_count == 0u ||
      design->component_count > R3_ADAPTER_COMPILER_MAX_COMPONENTS ||
      design->components == NULL || resolution->components == NULL)
    return false;

  components = (AdapterComponent *)arena_alloc_array(arena, sizeof(*components),
                                                     design->component_count);
  if (components == NULL) {
    if (out_memory_failure != NULL)
      *out_memory_failure = true;
    return false;
  }
  memset(components, 0, sizeof(*components) * design->component_count);

  if (options->jlc_catalogue_count != 0u) {
    out->supplier_matches =
        (CopperR3KicadAdapterSupplierMatch *)arena_alloc_array(
            arena, sizeof(*out->supplier_matches), design->component_count);
    if (out->supplier_matches == NULL) {
      if (out_memory_failure != NULL)
        *out_memory_failure = true;
      return false;
    }
    memset(out->supplier_matches, 0,
           sizeof(*out->supplier_matches) * design->component_count);
    out->supplier_match_capacity = design->component_count;
  }

  for (size_t i = 0u; i < design->component_count; ++i) {
    const CopperIntentComponent *component = &design->components[i];
    const CopperIntentResolvedComponent *resolved = NULL;
    if (!compiler_reference_valid(component->reference) ||
        !text_nonempty(component->value))
      goto cleanup;
    for (size_t j = 0u; j < resolution->component_count; ++j) {
      const CopperIntentResolvedComponent *candidate =
          &resolution->components[j];
      if (candidate->intent != NULL &&
          text_equal(candidate->intent->reference, component->reference)) {
        if (resolved != NULL)
          goto cleanup;
        resolved = candidate;
      }
    }
    if (resolved == NULL || resolved->selected == NULL ||
        resolved->selected->part == NULL || !resolved->usable_for_topology ||
        !resolved->pin_map_complete)
      goto cleanup;
    const PartRecord *part = resolved->selected->part;
    if ((text_nonempty(component->symbol_id) &&
         !text_equal(component->symbol_id, part->symbol_id)) ||
        (text_nonempty(component->footprint_id) &&
         !text_equal(component->footprint_id, part->footprint_id)) ||
        !validate_component_asset_boundary(component, resolved, part))
      goto cleanup;
    components[i].intent = component;
    components[i].resolved = resolved;
    components[i].supplier_part = NULL;
    components[i].supplier_identity_conflict = false;

    /*
     * Supplier sourcing is optional. With no supplier catalogues configured,
     * the existing PartRecord LCSC value is retained unchanged.
     */
    if (options->jlc_catalogue_count != 0u) {
      size_t supplier_match_count = 0u;

      const JlcPart *supplier =
          find_supplier_part_by_id(options, part, &supplier_match_count);

      bool identity_conflict =
          supplier_match_count > 1u ||
          (supplier_match_count == 1u &&
           (!supplier_identity_matches_part(supplier, part) ||
            (text_nonempty(part->lcsc_id) &&
             !text_equal(part->lcsc_id, supplier->lcsc_id))));

      if (identity_conflict) {
        components[i].supplier_identity_conflict = true;
        ++out->supplier_identity_conflict_count;

        if (!add_issue(
                arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_GAP,
                "JLC_SUPPLIER_IDENTITY_CONFLICT", component->reference,
                "The offline JLC catalogue matched this engineering part ID, "
                "but supplier identity fields disagreed or multiple supplier "
                "records matched. The supplier LCSC ID is withheld."))
          goto cleanup;
      } else if (supplier_match_count == 1u) {
        components[i].supplier_part = supplier;
        ++out->supplier_matched_count;
        if (!add_supplier_match(arena, out, component->reference, part,
                                supplier))
          goto cleanup;

        /*
         * Stale stock/price information does not invalidate the part's
         * identity link. It is counted separately from identity matching.
         */
        if (supplier->availability_stale)
          ++out->supplier_stale_count;
      } else if (!text_nonempty(part->lcsc_id)) {
        ++out->supplier_unsourced_count;
      }
    }

    if (!source_is_verified(&part->identity_source)) {
      if (part->kind == PART_KIND_INVALID)
        goto cleanup;
    }
  }

  qsort(components, design->component_count, sizeof(*components),
        component_compare);

  /* Validate all source connections and no-connect declarations against the
   * exact resolved pin map before projecting into compiler-v1 JSON. */
  for (size_t i = 0u; i < design->connection_count; ++i) {
    const CopperIntentConnection *connection = &design->connections[i];
    size_t component_index = SIZE_MAX;
    for (size_t ci = 0u; ci < design->component_count; ++ci)
      if (text_equal(components[ci].intent->reference, connection->reference)) {
        component_index = ci;
        break;
      }
    if (component_index == SIZE_MAX || connection->pin == NULL ||
        connection->net == NULL ||
        find_part_pin_map(components[component_index].resolved->selected->part,
                          connection->pin) == NULL)
      goto cleanup;
  }
  for (size_t i = 0u; i < design->no_connect_count; ++i) {
    const CopperIntentNoConnect *no_connect = &design->no_connects[i];
    size_t component_index = SIZE_MAX;
    for (size_t ci = 0u; ci < design->component_count; ++ci)
      if (text_equal(components[ci].intent->reference, no_connect->reference)) {
        component_index = ci;
        break;
      }
    if (component_index == SIZE_MAX || no_connect->pin == NULL ||
        find_part_pin_map(components[component_index].resolved->selected->part,
                          no_connect->pin) == NULL)
      goto cleanup;
  }

  for (size_t ci = 0u; ci < design->component_count; ++ci) {
    const PartRecord *part = components[ci].resolved->selected->part;
    if (part->pin_count > SIZE_MAX - net_capacity)
      goto cleanup;
    net_capacity += part->pin_count;
  }
  net_names = net_capacity != 0u ? (const char **)arena_alloc_array(
                                       arena, sizeof(*net_names), net_capacity)
                                 : NULL;
  net_counts = net_capacity != 0u
                   ? (size_t *)arena_alloc_array(arena, sizeof(*net_counts),
                                                 net_capacity)
                   : NULL;
  if (net_capacity != 0u && (net_names == NULL || net_counts == NULL)) {
    if (out_memory_failure != NULL)
      *out_memory_failure = true;
    goto cleanup;
  }

  for (size_t ci = 0u; ci < design->component_count; ++ci) {
    const CopperIntentComponent *component = components[ci].intent;
    const PartRecord *part = components[ci].resolved->selected->part;
    for (size_t pi = 0u; pi < part->pin_count; ++pi) {
      const PartPinMap *mapping = &part->pins[pi];
      size_t connection_matches = 0u;
      size_t no_connect_matches = find_no_connect_count(
          design, component->reference, mapping->symbol_pin);
      const CopperIntentConnection *connection =
          find_connection(design, component->reference, mapping->symbol_pin,
                          &connection_matches);
      if (connection_matches > 1u || no_connect_matches > 1u ||
          (connection_matches != 0u && no_connect_matches != 0u) ||
          (connection_matches == 0u && no_connect_matches == 0u))
        goto cleanup;
      if (connection != NULL) {
        size_t net_index = SIZE_MAX;
        for (size_t ni = 0u; ni < net_count; ++ni)
          if (text_equal(net_names[ni], connection->net)) {
            net_index = ni;
            break;
          }
        if (net_index == SIZE_MAX) {
          if (net_count >= net_capacity)
            goto cleanup;
          net_index = net_count++;
          net_names[net_index] = connection->net;
          net_counts[net_index] = 0u;
        }
        ++net_counts[net_index];
      }
    }
  }

  if (net_count != design->net_count)
    goto cleanup; /* Do not silently drop unused or unrepresented net
                   * records.
                   */

  for (size_t ni = 0u; ni < net_count; ++ni) {
    if (net_counts[ni] < 2u)
      goto cleanup;
    size_t metadata_matches = 0u;
    const CopperIntentNet *net = NULL;
    for (size_t i = 0u; i < design->net_count; ++i) {
      if (text_equal(design->nets[i].name, net_names[ni])) {
        net = &design->nets[i];
        ++metadata_matches;
      }
    }
    if (metadata_matches != 1u)
      goto cleanup;
    if (text_nonempty(net->purpose) &&
        !add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                   "NET_PURPOSE_NOT_PROPAGATED", NULL,
                   "compiler-v1 does not yet emit semantic net-purpose "
                   "metadata; the source R3 intent is preserved."))
      goto cleanup;
    if (net->has_source &&
        !add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                   "EXTERNAL_SOURCE_METADATA_NOT_PROPAGATED", NULL,
                   "The explicit external-source declaration remains in the "
                   "preserved R3 source; compiler-v1 does not yet emit it into "
                   "the KiCad design."))
      goto cleanup;
  }

  for (size_t i = 0u; i < r3_result->requirement_count; ++i) {
    if ((unsigned)r3_result->requirements[i].verdict >
        COPPER_R3_VERDICT_UNVERIFIED)
      goto cleanup;
    if (r3_result->requirements[i].verdict == COPPER_R3_VERDICT_FAIL)
      goto cleanup;
    if (r3_result->requirements[i].verdict == COPPER_R3_VERDICT_UNVERIFIED &&
        !add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_GAP,
                   "R3_REQUIREMENT_UNVERIFIED",
                   r3_result->requirements[i].subject,
                   r3_result->requirements[i].message != NULL
                       ? r3_result->requirements[i].message
                       : "An R3 requirement is not verified; output is a "
                         "candidate only."))
      goto cleanup;
  }
  for (size_t i = 0u; i < r3_result->constraint_count; ++i) {
    if ((unsigned)r3_result->constraints[i].verdict >
        COPPER_R3_VERDICT_UNVERIFIED)
      goto cleanup;
    if (r3_result->constraints[i].verdict == COPPER_R3_VERDICT_FAIL)
      goto cleanup;
    if (r3_result->constraints[i].verdict == COPPER_R3_VERDICT_UNVERIFIED &&
        !add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_GAP,
                   "R3_CONSTRAINT_UNVERIFIED",
                   r3_result->constraints[i].subject,
                   r3_result->constraints[i].message != NULL
                       ? r3_result->constraints[i].message
                       : "An R3 constraint is not verified; output is a "
                         "candidate only."))
      goto cleanup;
  }

  if (options->jlc_catalogue_count != 0u) {
    for (size_t i = 0u; i < design->component_count; ++i) {
      if (!components[i].supplier_identity_conflict &&
          components[i].supplier_part == NULL &&
          !text_nonempty(components[i].resolved->selected->part->lcsc_id)) {
        if (!add_issue(
                arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                "JLC_PART_NOT_LISTED", components[i].intent->reference,
                "Component engineering part ID was not found in the offline "
                "supplier catalogue."))
          goto cleanup;
      }
    }
  }

  if (r3_intent->assumption_count != 0u &&
      !add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                 "ASSUMPTIONS_RETAINED_IN_SOURCE", NULL,
                 "R3 assumptions are preserved in .copper/r3_intent.json; "
                 "compiler-v1 does not interpret physical assumptions."))
    goto cleanup;
  if (design->requirement_count != 0u &&
      !add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                 "DESIGN_REQUIREMENTS_RETAINED_IN_SOURCE", NULL,
                 "Electrical/design requirements remain in the preserved R3 "
                 "source and are not embedded as native KiCad rule objects."))
    goto cleanup;
  if (dfm_has_unemitted_fields(design)) {
    if (!add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                   "FABRICATION_RULES_PARTIALLY_EMITTED", NULL,
                   "Only directly equivalent KiCad DRC rules are emitted. "
                   "Remaining Copper fabrication constraints are preserved in "
                   "R3 and listed as unsupported in the adapter report."))
      goto cleanup;
  }
  if (!add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                 "INITIAL_BOARD_UNROUTED", NULL,
                 "compiler-v1 generates an initial un-routed board with no "
                 "tracks or vias. R7 must establish physical connectivity."))
    goto cleanup;
  if (!add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                 "INITIAL_PLACEMENT_NOT_LEGALIZED", NULL,
                 "compiler-v1 places footprints on a deterministic preview "
                 "grid; R7 must legalize placement against board edges, "
                 "courtyards, keepouts and placement constraints."))
    goto cleanup;

  /* Emit explicit net-class membership. KiCad's project file stores class
   * definitions and a net-name -> class-array assignment map. If the intent
   * does not specify per-class widths, use the KiCad Default class baseline
   * as provisional values; the report continues to mark manufacturing rules
   * unverified until a fabricator profile is applied. */
  adapter_buffer_append(
      &buffer, "{\n  \"schema\": \"copper.design-intent\",\n  "
               "\"schema_version\": 1,\n  \"project\": {\n    \"name\": ");
  adapter_buffer_json_string(&buffer, project_name);
  adapter_buffer_append(&buffer, ",\n    \"board\": {\"width_mm\": ");
  (void)append_board_dimension_mm(&buffer, options->board_width_nm);
  adapter_buffer_append(&buffer, ", \"height_mm\": ");
  (void)append_board_dimension_mm(&buffer, options->board_height_nm);
  adapter_buffer_append(&buffer, ", \"layers\": 2},\n    \"net_classes\": [");
  bool emitted_class = false;
  for (size_t ni = 0u; ni < design->net_count; ++ni) {
    const char *class_name = design->nets[ni].net_class;
    if (!text_nonempty(class_name) || text_equal(class_name, "Default"))
      continue;
    bool already = false;
    for (size_t prior = 0u; prior < ni; ++prior)
      if (text_equal(design->nets[prior].net_class, class_name))
        already = true;
    if (already)
      continue;
    if (emitted_class)
      adapter_buffer_append(&buffer, ",");
    emitted_class = true;
    adapter_buffer_append(&buffer, "{\"name\":");
    adapter_buffer_json_string(&buffer, class_name);
    adapter_buffer_append(&buffer, ",\"nets\":[");
    bool emitted_net = false;
    for (size_t nj = 0u; nj < design->net_count; ++nj) {
      if (!text_equal(design->nets[nj].net_class, class_name))
        continue;
      if (emitted_net)
        adapter_buffer_append(&buffer, ",");
      emitted_net = true;
      adapter_buffer_json_string(&buffer, design->nets[nj].name);
    }
    adapter_buffer_append(&buffer, "],\"clearance_mm\":");
    int64_t clearance =
        design->dfm_was_supplied && design->dfm.preferred_clearance_nm > 0
            ? design->dfm.preferred_clearance_nm
            : INT64_C(200000);
    (void)append_board_dimension_mm(&buffer, clearance);
    adapter_buffer_append(&buffer, ",\"track_width_mm\":");
    int64_t track =
        design->dfm_was_supplied && design->dfm.preferred_track_width_nm > 0
            ? design->dfm.preferred_track_width_nm
            : INT64_C(200000);
    (void)append_board_dimension_mm(&buffer, track);
    adapter_buffer_append(&buffer, "}");
  }
  adapter_buffer_append(&buffer, "],\n    \"board_rules\": {");
  bool emitted_rule = false;
#define EMIT_DFM_RULE(field, key)                                              \
  do {                                                                         \
    if (design->dfm.field > 0) {                                               \
      if (emitted_rule)                                                        \
        adapter_buffer_append(&buffer, ",");                                   \
      emitted_rule = true;                                                     \
      adapter_buffer_json_string(&buffer, key);                                \
      adapter_buffer_append(&buffer, ":");                                     \
      (void)append_board_dimension_mm(&buffer, design->dfm.field);             \
    }                                                                          \
  } while (0)
  EMIT_DFM_RULE(min_clearance_nm, "min_clearance_mm");
  EMIT_DFM_RULE(min_track_width_nm, "min_track_width_mm");
  EMIT_DFM_RULE(min_via_diameter_nm, "min_via_diameter_mm");
  EMIT_DFM_RULE(min_via_annular_ring_nm, "min_via_annular_width_mm");
  EMIT_DFM_RULE(min_copper_to_edge_nm, "min_copper_edge_clearance_mm");
  EMIT_DFM_RULE(min_silkscreen_to_pad_nm, "min_silk_clearance_mm");
  EMIT_DFM_RULE(min_silkscreen_text_height_nm, "min_text_height_mm");
  EMIT_DFM_RULE(min_silkscreen_line_nm, "min_silk_line_width_mm");
#undef EMIT_DFM_RULE
  adapter_buffer_append(&buffer, "}\n  },\n  \"components\": [\n");

  for (size_t ci = 0u; ci < design->component_count; ++ci) {
    const CopperIntentComponent *component = components[ci].intent;
    const PartRecord *part = components[ci].resolved->selected->part;
    const PartPinMap **pin_maps = (const PartPinMap **)arena_alloc_array(
        arena, sizeof(*pin_maps), part->pin_count);
    if (pin_maps == NULL) {
      if (out_memory_failure != NULL)
        *out_memory_failure = true;
      goto cleanup;
    }
    for (size_t pi = 0u; pi < part->pin_count; ++pi)
      pin_maps[pi] = &part->pins[pi];
    qsort(pin_maps, part->pin_count, sizeof(*pin_maps), pin_map_compare);

    adapter_buffer_append(&buffer, "    {\"reference\": ");
    adapter_buffer_json_string(&buffer, component->reference);
    adapter_buffer_append(&buffer, ", \"value\": ");
    adapter_buffer_json_string(&buffer, component->value);
    adapter_buffer_append(&buffer, ", \"symbol_id\": ");
    adapter_buffer_json_string(&buffer, part->symbol_id);
    adapter_buffer_append(&buffer, ", \"footprint_id\": ");
    adapter_buffer_json_string(&buffer, part->footprint_id);
    adapter_buffer_append(&buffer, ", \"part_id\": ");
    adapter_buffer_json_string(&buffer, part->id);
    adapter_buffer_append(&buffer, ", \"manufacturer\": ");
    adapter_buffer_json_string(&buffer,
                               part->manufacturer ? part->manufacturer : "");
    adapter_buffer_append(&buffer, ", \"mpn\": ");
    adapter_buffer_json_string(&buffer, part->mpn ? part->mpn : "");

    const char *output_lcsc_id = part->lcsc_id;

    if (components[ci].supplier_identity_conflict) {
      output_lcsc_id = NULL;
    } else if (components[ci].supplier_part != NULL) {
      output_lcsc_id = components[ci].supplier_part->lcsc_id;
    }

    adapter_buffer_append(&buffer, ", \"lcsc_id\": ");
    adapter_buffer_json_string(&buffer,
                               output_lcsc_id != NULL ? output_lcsc_id : "");

    adapter_buffer_append(&buffer, ", \"datasheet\": ");
    adapter_buffer_json_string(&buffer, part->datasheet ? part->datasheet : "");
    adapter_buffer_append(&buffer, ", \"identity_status\": ");
    adapter_buffer_json_string(
        &buffer,
        source_is_verified(&part->identity_source) ? "VERIFIED" : "UNVERIFIED");
    adapter_buffer_append(&buffer, ", \"identity_source_url\": ");
    adapter_buffer_json_string(
        &buffer, part->identity_source.url ? part->identity_source.url : "");
    adapter_buffer_append(&buffer, ", \"identity_source_document\": ");
    adapter_buffer_json_string(&buffer, part->identity_source.document
                                            ? part->identity_source.document
                                            : "");
    adapter_buffer_append(&buffer, ", \"identity_verified_by\": ");
    adapter_buffer_json_string(&buffer, part->identity_source.verified_by
                                            ? part->identity_source.verified_by
                                            : "");
    adapter_buffer_append(&buffer, ", \"identity_verified_on\": ");
    adapter_buffer_json_string(&buffer, part->identity_source.verified_on
                                            ? part->identity_source.verified_on
                                            : "");
    adapter_buffer_append(&buffer, ", \"simulation_model_id\": ");
    adapter_buffer_json_string(&buffer, part->model_id ? part->model_id : "");
    adapter_buffer_append(&buffer, ", \"pins\": [");
    for (size_t pi = 0u; pi < part->pin_count; ++pi) {
      size_t connection_matches = 0u;
      const CopperIntentConnection *connection =
          find_connection(design, component->reference,
                          pin_maps[pi]->symbol_pin, &connection_matches);
      adapter_buffer_append(&buffer, pi == 0u ? "\n" : ",\n");
      adapter_buffer_append(&buffer, "      {\"symbol_pin\": ");
      adapter_buffer_json_string(&buffer, pin_maps[pi]->symbol_pin);
      adapter_buffer_append(&buffer, ", \"pad\": ");
      adapter_buffer_json_string(&buffer, pin_maps[pi]->footprint_pad);
      if (connection_matches == 1u) {
        adapter_buffer_append(&buffer, ", \"net\": ");
        adapter_buffer_json_string(&buffer, connection->net);
      }
      adapter_buffer_append(&buffer, "}");
    }
    if (part->pin_count != 0u)
      adapter_buffer_append(&buffer, "\n    ");
    adapter_buffer_append(&buffer, "]}");
    if (ci + 1u != design->component_count)
      adapter_buffer_append(&buffer, ",");
    adapter_buffer_append(&buffer, "\n");
  }
  adapter_buffer_append(&buffer, "  ]\n}\n");

  if (buffer.failed) {
    if (out_memory_failure != NULL)
      *out_memory_failure = true;
    goto cleanup;
  }
  if (buffer.length == 0u || buffer.length > R3_ADAPTER_JSON_LIMIT)
    goto cleanup;
  if (!adapter_buffer_copy_to_arena(arena, &buffer, out_json)) {
    if (out_memory_failure != NULL)
      *out_memory_failure = true;
    goto cleanup;
  }
  if (out_length != NULL)
    *out_length = buffer.length;

  out->component_count = design->component_count;
  out->net_count = net_count;
  out->net_class_count = adapter_count_net_classes(design);
  out->net_assignment_count = adapter_count_net_assignments(design);
  out->board_rule_count = adapter_count_board_rules(design);
  out->netclass_dimensions_provisional =
      adapter_netclass_dimensions_provisional(design);
  if (out->netclass_dimensions_provisional &&
      !add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                 "NET_CLASS_DIMENSIONS_PROVISIONAL", NULL,
                 "Power/Signal net classes are emitted, but no class-specific "
                 "width/clearance profile was supplied; KiCad Default baseline "
                 "values are provisional and are not fabrication-qualified."))
    goto cleanup;
  if (out->board_rule_count > 0u &&
      !add_issue(arena, out, COPPER_R3_KICAD_ADAPTER_ISSUE_WARNING,
                 "NATIVE_RULES_SETTINGS_ONLY", NULL,
                 "Supported DFM constraints were emitted into the KiCad 9 "
                 "project rules and read back by Copper; this does not "
                 "evaluate board geometry. Run native KiCad DRC before "
                 "treating any rule as satisfied."))
    goto cleanup;
  out->no_connect_count = 0u;
  for (size_t ci = 0u; ci < design->component_count; ++ci) {
    const PartRecord *part = components[ci].resolved->selected->part;
    out->pin_count += part->pin_count;
    for (size_t pi = 0u; pi < part->pin_count; ++pi)
      if (find_no_connect_count(design, components[ci].intent->reference,
                                part->pins[pi].symbol_pin) == 1u)
        ++out->no_connect_count;
  }
  free(buffer.data);
  return true;

cleanup:
  free(buffer.data);
  return false;
}

static size_t adapter_count_net_classes(const CopperDesignIntent *design) {
  size_t count = 0u;
  if (!design)
    return 0u;
  for (size_t i = 0u; i < design->net_count; ++i) {
    const char *name = design->nets[i].net_class;
    if (!text_nonempty(name) || text_equal(name, "Default"))
      continue;
    bool found = false;
    for (size_t j = 0u; j < i; ++j)
      if (text_equal(design->nets[j].net_class, name))
        found = true;
    if (!found)
      ++count;
  }
  return count;
}

static size_t adapter_count_net_assignments(const CopperDesignIntent *design) {
  size_t count = 0u;
  if (!design)
    return 0u;
  for (size_t i = 0u; i < design->net_count; ++i)
    if (text_nonempty(design->nets[i].net_class) &&
        !text_equal(design->nets[i].net_class, "Default"))
      ++count;
  return count;
}

static size_t adapter_count_board_rules(const CopperDesignIntent *design) {
  if (!design)
    return 0u;
  const int64_t values[] = {design->dfm.min_clearance_nm,
                            design->dfm.min_track_width_nm,
                            design->dfm.min_via_diameter_nm,
                            design->dfm.min_via_annular_ring_nm,
                            design->dfm.min_copper_to_edge_nm,
                            design->dfm.min_silkscreen_to_pad_nm,
                            design->dfm.min_silkscreen_text_height_nm,
                            design->dfm.min_silkscreen_line_nm};
  size_t count = 0u;
  for (size_t i = 0u; i < sizeof(values) / sizeof(values[0]); ++i)
    if (values[i] > 0)
      ++count;
  return count;
}

static bool
adapter_netclass_dimensions_provisional(const CopperDesignIntent *design) {
  if (!design || adapter_count_net_classes(design) == 0u)
    return false;
  return !design->dfm_was_supplied ||
         design->dfm.preferred_track_width_nm <= 0 ||
         design->dfm.preferred_clearance_nm <= 0;
}

static bool adapter_report_write(const CopperR3KicadAdapterResult *result,
                                 const char *source_hash, char *out_path,
                                 size_t out_path_capacity) {
  AdapterBuffer buffer = {0};
  char directory[FS_PATH_MAX];
  if (result == NULL || result->compiler.project_directory == NULL ||
      fs_path_join(directory, sizeof(directory),
                   result->compiler.project_directory, ".copper") != FS_OK ||
      fs_path_join(out_path, out_path_capacity, directory,
                   "r3_adapter_report.json") != FS_OK)
    return false;

  adapter_buffer_append(
      &buffer, "{\n  \"schema\": \"copper.r3-kicad-adapter-report\",\n  "
               "\"schema_version\": 1,\n  \"adapter_status\": ");
  adapter_buffer_json_string(
      &buffer,
      result->status == COPPER_R3_KICAD_ADAPTER_PARTIAL ? "PARTIAL" : "PASS");
  adapter_buffer_append(&buffer, ",\n  \"source_r3_sha256\": ");
  adapter_buffer_json_string(&buffer, source_hash);
  adapter_buffer_append(&buffer, ",\n  \"compiler_intent_sha256\": ");
  adapter_buffer_json_string(&buffer, result->compiler.intent_hash_sha256);
  adapter_buffer_append(&buffer, ",\n  \"compiler_design_sha256\": ");
  adapter_buffer_json_string(&buffer, result->compiler.design_hash_sha256);
  adapter_buffer_format(
      &buffer,
      ",\n  \"counts\": {"
      "\"components\": %zu, "
      "\"pins\": %zu, "
      "\"nets\": %zu, "
      "\"no_connects\": %zu, "
      "\"unverified_parts\": %zu"
      "},\n"
      "  \"native_settings\": {"
      "\"net_class_count\": %zu, "
      "\"net_assignment_count\": %zu, "
      "\"board_rule_count\": %zu, "
      "\"netclass_dimensions_provisional\": %s"
      "},\n"
      "  \"supplier_sourcing\": {"
      "\"catalogue_count\": %zu, "
      "\"matched\": %zu, "
      "\"unsourced\": %zu, "
      "\"stale_availability\": %zu, "
      "\"identity_conflicts\": %zu, "
      "\"matches\": [",
      result->component_count, result->pin_count, result->net_count,
      result->no_connect_count, result->unverified_part_count,
      result->net_class_count, result->net_assignment_count,
      result->board_rule_count,
      result->netclass_dimensions_provisional ? "true" : "false",
      result->supplier_catalogue_count, result->supplier_matched_count,
      result->supplier_unsourced_count, result->supplier_stale_count,
      result->supplier_identity_conflict_count);
  for (size_t i = 0u; i < result->supplier_match_count; ++i) {
    const CopperR3KicadAdapterSupplierMatch *m = &result->supplier_matches[i];
    adapter_buffer_append(&buffer, i == 0u ? "" : ", ");
    adapter_buffer_append(&buffer, "{\"reference\": ");
    adapter_buffer_json_string(&buffer, m->reference);
    adapter_buffer_append(&buffer, ", \"part_id\": ");
    adapter_buffer_json_string(&buffer, m->part_id);
    adapter_buffer_append(&buffer, ", \"lcsc_id\": ");
    adapter_buffer_json_string(&buffer, m->lcsc_id);
    adapter_buffer_append(&buffer, ", \"mpn\": ");
    adapter_buffer_json_string(&buffer, m->mpn);
    adapter_buffer_append(&buffer, ", \"manufacturer\": ");
    adapter_buffer_json_string(&buffer, m->manufacturer);
    adapter_buffer_format(&buffer, ", \"availability_stale\": %s}",
                          m->availability_stale ? "true" : "false");
  }
  adapter_buffer_append(&buffer, "]\n  },\n  \"issues\": [");
  for (size_t i = 0u; i < result->issue_count; ++i) {
    const CopperR3KicadAdapterIssue *issue = &result->issues[i];
    adapter_buffer_append(&buffer, i == 0u ? "\n" : ",\n");
    adapter_buffer_append(&buffer, "    {\"severity\": ");
    adapter_buffer_json_string(
        &buffer, issue->severity == COPPER_R3_KICAD_ADAPTER_ISSUE_GAP
                     ? "UNVERIFIED"
                     : "WARNING");
    adapter_buffer_append(&buffer, ", \"code\": ");
    adapter_buffer_json_string(&buffer, issue->code);
    adapter_buffer_append(&buffer, ", \"reference\": ");
    adapter_buffer_json_string(&buffer, issue->reference);
    adapter_buffer_append(&buffer, ", \"message\": ");
    adapter_buffer_json_string(&buffer, issue->message);
    adapter_buffer_append(&buffer, "}");
  }
  if (result->issue_count != 0u)
    adapter_buffer_append(&buffer, "\n  ");
  adapter_buffer_append(&buffer, "]\n}\n");

  if (buffer.failed || fs_write_file_atomic_exclusive(out_path, buffer.data,
                                                      buffer.length) != FS_OK) {
    free(buffer.data);
    return false;
  }
  free(buffer.data);
  return true;
}

const char *
copper_r3_kicad_adapter_status_name(CopperR3KicadAdapterStatus status) {
  static const char *const names[] = {
      "PASS",         "PARTIAL",        "ERR_ARGUMENT", "ERR_READINESS",
      "ERR_PIPELINE", "ERR_RESOLUTION", "ERR_ASSET",    "ERR_UNSUPPORTED",
      "ERR_MEMORY",   "ERR_COMPILER",   "ERR_IO"};
  return (unsigned)status < sizeof(names) / sizeof(names[0]) ? names[status]
                                                             : "UNKNOWN";
}

CopperR3KicadAdapterStatus
copper_r3_kicad_adapter_compile(Arena *arena, const CopperR3Intent *intent,
                                const CopperR3PipelineResult *pipeline_result,
                                const CopperR3KicadAdapterOptions *options,
                                CopperR3KicadAdapterResult *out) {
  const CopperDesignIntent *design;
  const CopperIntentResolution *resolution;
  const char *compiler_json = NULL;
  size_t compiler_json_length = 0u;
  char project_name[65];
  char source_hash[65];
  char source_path[FS_PATH_MAX];
  char report_path[FS_PATH_MAX];
  char copper_directory[FS_PATH_MAX];
  CopperKicadCompileOptions compile_options;
  FsStatus write_status;
  size_t issue_capacity;
  bool projection_memory_failure = false;

  if (out != NULL)
    memset(out, 0, sizeof(*out));
  if (arena == NULL || intent == NULL || pipeline_result == NULL ||
      options == NULL || out == NULL ||
      !text_nonempty(options->output_parent) ||
      !text_nonempty(options->symbol_root) ||
      !text_nonempty(options->footprint_root) ||
      options->board_width_nm < R3_ADAPTER_COMPILER_MIN_WIDTH_NM ||
      options->board_width_nm > R3_ADAPTER_COMPILER_MAX_WIDTH_NM ||
      options->board_height_nm < R3_ADAPTER_COMPILER_MIN_HEIGHT_NM ||
      options->board_height_nm > R3_ADAPTER_COMPILER_MAX_HEIGHT_NM ||
      !text_nonempty(options->source_r3_json) ||
      options->source_r3_json_length == 0u ||
      options->source_r3_json_length > R3_ADAPTER_JSON_LIMIT ||
      memchr(options->source_r3_json, '\0', options->source_r3_json_length) !=
          NULL)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_ARGUMENT,
                        "Adapter arguments, explicit board dimensions and "
                        "exact source R3 JSON are required.");

  if ((intent->requirement_count != 0u && intent->requirements == NULL) ||
      (intent->assumption_count != 0u && intent->assumptions == NULL) ||
      (intent->constraint_count != 0u && intent->constraints == NULL) ||
      (intent->clarification_count != 0u && intent->clarifications == NULL) ||
      (intent->has_design &&
       ((intent->design.component_count != 0u &&
         intent->design.components == NULL) ||
        (intent->design.net_count != 0u && intent->design.nets == NULL) ||
        (intent->design.connection_count != 0u &&
         intent->design.connections == NULL) ||
        (intent->design.no_connect_count != 0u &&
         intent->design.no_connects == NULL) ||
        (intent->design.requirement_count != 0u &&
         intent->design.requirements == NULL))))
    return adapter_fail(
        out, COPPER_R3_KICAD_ADAPTER_ERR_ARGUMENT,
        "R3 intent contains a non-zero count with missing array storage.");

  if (!intent->has_design || copper_r3_readiness(intent) != COPPER_R3_READY ||
      pipeline_result->readiness != COPPER_R3_READY)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_READINESS,
                        "R3 intent is not READY; resolve blocking "
                        "clarifications and required "
                        "assumptions before compilation.");
  if (!pipeline_result->pipeline_executed || !pipeline_result->design_adapted ||
      (pipeline_result->pipeline_status != COPPER_DESIGN_PIPELINE_OK &&
       pipeline_result->pipeline_status != COPPER_DESIGN_PIPELINE_PARTIAL) ||
      (pipeline_result->pipeline.status != COPPER_DESIGN_PIPELINE_OK &&
       pipeline_result->pipeline.status != COPPER_DESIGN_PIPELINE_PARTIAL) ||
      pipeline_result->fail_count != 0u)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE,
                        "A successful R3 pipeline run with no failed "
                        "requirements or constraints is required.");
  if (pipeline_result->requirement_count != intent->requirement_count ||
      pipeline_result->constraint_count != intent->constraint_count ||
      (pipeline_result->requirement_count != 0u &&
       pipeline_result->requirements == NULL) ||
      (pipeline_result->constraint_count != 0u &&
       pipeline_result->constraints == NULL))
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE,
                        "R3 requirement/constraint results are missing or "
                        "inconsistent with the parsed source.");
  if (!pipeline_result->pipeline.intent_parsed ||
      pipeline_result->pipeline.intent == NULL)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE,
                        "The executed R3 pipeline did not preserve its "
                        "parsed design intent.");
  if (!pipeline_design_matches_r3(intent, pipeline_result->pipeline.intent))
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE,
                        "The executed pipeline design does not match the "
                        "supplied R3 source intent.");
  if (!pipeline_result->pipeline.topology_complete)
    return adapter_fail(
        out, COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE,
        "R3 logical topology is incomplete; native generation is blocked.");
  if (!pipeline_result->pipeline.bindings_complete)
    return adapter_fail(
        out, COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE,
        "R3 circuit bindings are incomplete; native generation is blocked.");
  if (!pipeline_result->pipeline.engineering.simulation_converged)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_PIPELINE,
                        "The R3 DC MNA baseline did not converge; native "
                        "generation is blocked.");

  design = pipeline_result->pipeline.intent;
  resolution = &pipeline_result->pipeline.resolution;
  if (design->dfm.layer_count != 2u)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_UNSUPPORTED,
                        "Native compiler-v1 supports exactly two copper "
                        "layers; the R3 layer constraint is not two.");
  if (!resolution->usable_for_topology || !resolution->all_parts_resolved ||
      !resolution->all_connections_resolved ||
      !resolution->all_no_connects_resolved ||
      resolution->component_count != design->component_count ||
      resolution->components == NULL)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_RESOLUTION,
                        "R2 resolution is incomplete; every component, "
                        "connection and explicit no-connect must be resolved.");
  if (!resolution->asset_check_requested || !resolution->all_assets_checked ||
      !resolution->all_assets_resolved)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_ASSET,
                        "R4 generation requires resolved local KiCad symbols, "
                        "footprints and explicit pin-to-pad mappings.");
  uint32_t effective_component_limit = options->maximum_components != 0u
                                           ? options->maximum_components
                                           : R3_ADAPTER_COMPILER_MAX_COMPONENTS;
  if (effective_component_limit > R3_ADAPTER_COMPILER_MAX_COMPONENTS)
    effective_component_limit = R3_ADAPTER_COMPILER_MAX_COMPONENTS;
  if (design->component_count > effective_component_limit)
    return adapter_fail(
        out, COPPER_R3_KICAD_ADAPTER_ERR_UNSUPPORTED,
        "Component count exceeds the configured compiler-v1 limit.");
  if (!compare_source_r3(arena, intent, options->source_r3_json,
                         options->source_r3_json_length))
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_ARGUMENT,
                        "The supplied source JSON does not match the parsed R3 "
                        "intent; refusing to attach unrelated provenance.");
  digest_hex(options->source_r3_json, options->source_r3_json_length,
             source_hash);
  out->source_r3_sha256 = adapter_arena_copy(arena, source_hash);
  if (out->source_r3_sha256 == NULL)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_MEMORY,
                        "Could not store the source R3 digest.");

  if (!project_name_make(design, source_hash, project_name))
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_UNSUPPORTED,
                        "Design ID/name is invalid and a source-hash fallback "
                        "could not be generated.");
  if (design->component_count == 0u || design->components == NULL ||
      (design->connection_count != 0u && design->connections == NULL) ||
      (design->no_connect_count != 0u && design->no_connects == NULL) ||
      (design->net_count != 0u && design->nets == NULL))
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_RESOLUTION,
                        "The resolved design contains missing "
                        "component/net/connection storage.");

  issue_capacity = 16u;
  if (intent->assumption_count > SIZE_MAX - issue_capacity ||
      pipeline_result->requirement_count >
          SIZE_MAX - issue_capacity - intent->assumption_count)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_MEMORY,
                        "Adapter issue capacity overflow.");
  issue_capacity +=
      intent->assumption_count + pipeline_result->requirement_count;
  if (pipeline_result->constraint_count > SIZE_MAX - issue_capacity ||
      design->net_count >
          (SIZE_MAX - issue_capacity - pipeline_result->constraint_count) / 3u)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_MEMORY,
                        "Adapter issue capacity overflow.");
  issue_capacity += pipeline_result->constraint_count + design->net_count * 3u;
  if (design->component_count > (SIZE_MAX - issue_capacity) / 3u)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_MEMORY,
                        "Adapter issue capacity overflow.");

  issue_capacity += design->component_count * 3u;
  out->issues = (CopperR3KicadAdapterIssue *)arena_alloc_array(
      arena, sizeof(*out->issues), issue_capacity);
  if (out->issues == NULL)
    return adapter_fail(out, COPPER_R3_KICAD_ADAPTER_ERR_MEMORY,
                        "Could not allocate adapter findings.");
  memset(out->issues, 0, sizeof(*out->issues) * issue_capacity);
  out->issue_capacity = issue_capacity;

  if (!append_compile_intent_json(arena, intent, pipeline_result, design,
                                  resolution, options, out, project_name,
                                  &compiler_json, &compiler_json_length,
                                  &projection_memory_failure))
    return adapter_fail(
        out,
        (projection_memory_failure ||
         out->status == COPPER_R3_KICAD_ADAPTER_ERR_MEMORY)
            ? COPPER_R3_KICAD_ADAPTER_ERR_MEMORY
            : COPPER_R3_KICAD_ADAPTER_ERR_UNSUPPORTED,
        (projection_memory_failure ||
         out->status == COPPER_R3_KICAD_ADAPTER_ERR_MEMORY)
            ? "Memory allocation failed while projecting the resolved R3 "
              "design."
            : "The resolved R3 design exceeds compiler-v1 capabilities or "
              "contains an ambiguous/unassigned pin, asset or net.");

  memset(&compile_options, 0, sizeof(compile_options));
  compile_options.output_parent = options->output_parent;
  compile_options.symbol_root = options->symbol_root;
  compile_options.footprint_root = options->footprint_root;
  compile_options.maximum_components = options->maximum_components;
  out->compiler_invoked = true;
  out->compiler_status =
      copper_kicad_design_compile_json(arena, &compile_options, compiler_json,
                                       compiler_json_length, &out->compiler);
  if (out->compiler_status != COPPER_KICAD_COMPILE_OK) {
    out->status = COPPER_R3_KICAD_ADAPTER_ERR_COMPILER;
    out->message = out->compiler.message != NULL
                       ? out->compiler.message
                       : "The native KiCad compiler rejected the projected "
                         "compiler-v1 design.";
    return out->status;
  }

  if (fs_path_join(copper_directory, sizeof(copper_directory),
                   out->compiler.project_directory, ".copper") != FS_OK ||
      fs_path_join(source_path, sizeof(source_path), copper_directory,
                   "r3_intent.json") != FS_OK ||
      fs_path_join(report_path, sizeof(report_path), copper_directory,
                   "r3_adapter_report.json") != FS_OK)
    goto io_rollback;
  write_status = fs_write_file_atomic_exclusive(
      source_path, options->source_r3_json, options->source_r3_json_length);
  if (write_status != FS_OK)
    goto io_rollback;

  out->status = out->issue_count == 0u ? COPPER_R3_KICAD_ADAPTER_OK
                                       : COPPER_R3_KICAD_ADAPTER_PARTIAL;
  if (!adapter_report_write(out, source_hash, report_path, sizeof(report_path)))
    goto io_rollback;

  out->source_r3_path = adapter_arena_copy(arena, source_path);
  out->adapter_report_path = adapter_arena_copy(arena, report_path);
  if (out->source_r3_path == NULL || out->adapter_report_path == NULL)
    goto io_rollback;
  out->message =
      out->status == COPPER_R3_KICAD_ADAPTER_OK
          ? "R3 design was projected into compiler-v1 and native KiCad "
            "artifacts passed the compiler's internal read-back gate."
          : "Native KiCad candidate generated; one or more "
            "R3/part/net/fabrication qualifications remain explicitly "
            "unresolved in the adapter report.";
  return out->status;

io_rollback:
  (void)fs_remove_tree(out->compiler.project_directory);
  out->status = COPPER_R3_KICAD_ADAPTER_ERR_IO;
  out->message =
      "Could not preserve R3 source and adapter report; generated project "
      "directory was removed to avoid a provenance-incomplete candidate.";
  return out->status;
}
