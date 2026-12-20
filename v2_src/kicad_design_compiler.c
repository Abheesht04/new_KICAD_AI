#include "kicad_design_compiler.h"
#include "project_kicad.h"

#include "IR.h"
#include "board.h"
#include "filesystem.h"
#include "json_extractor.h"
#include "schematic.h"
#include "sha256.h"

#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef COPPER_TESTING
static CopperKicadTestReadbackFault g_readback_fault_once =
    COPPER_KICAD_TEST_READBACK_FAULT_NONE;

void copper_kicad_test_inject_readback_fault_once(
    CopperKicadTestReadbackFault fault) {
  g_readback_fault_once = fault;
}

static bool apply_test_readback_fault(const char *schematic_path,
                                      const char *board_path) {
  const char *path = NULL;
  const char *corrupt_text = "(copper_test_readback_corruption";
  CopperKicadTestReadbackFault fault = g_readback_fault_once;
  g_readback_fault_once = COPPER_KICAD_TEST_READBACK_FAULT_NONE;

  if (fault == COPPER_KICAD_TEST_READBACK_FAULT_SCHEMATIC)
    path = schematic_path;
  else if (fault == COPPER_KICAD_TEST_READBACK_FAULT_BOARD)
    path = board_path;
  else
    return true;

  return path != NULL &&
         fs_write_file_atomic_replace(path, corrupt_text,
                                      strlen(corrupt_text)) == FS_OK;
}
#endif

#define COMPILER_MAX_COMPONENTS 64u
#define COMPILER_MAX_PINS 256u
#define COMPILER_PATH_CAP FS_PATH_MAX
#define COMPILER_TEXT_LIMIT (32u * 1024u * 1024u)

typedef struct CompilePin {
  const char *symbol_pin;
  const char *pad;
  const char *net;
} CompilePin;

typedef struct SymbolPinInfo {
  const char *number;
  const char *name;
  const char *electrical_type;
  int64_t x_nm;
  int64_t y_nm;
  int64_t angle_mdeg;
} SymbolPinInfo;

typedef struct CompileAsset {
  const char *lib_id;
  const char *nickname;
  const char *entry;
  IRNode *root;
  IRNode *definition;
  SymbolPinInfo *symbol_pins;
  size_t symbol_pin_count;
  const char **footprint_pads;
  size_t footprint_pad_count;
} CompileAsset;

typedef struct CompileComponent {
  const char *reference;
  const char *value;
  const char *symbol_id;
  const char *footprint_id;
  /* Physical catalogue identity is deliberately independent of the
   * simulation model. A connector can therefore retain its real footprint
   * while also carrying an ideal-source model for circuit analysis. */
  const char *part_id;
  const char *manufacturer;
  const char *mpn;
  const char *lcsc_id;
  const char *datasheet;
  const char *identity_status;
  const char *identity_source_url;
  const char *identity_source_document;
  const char *identity_verified_by;
  const char *identity_verified_on;
  const char *simulation_model_id;
  CompilePin *pins;
  size_t pin_count;
  int64_t board_x_nm;
  int64_t board_y_nm;
  int64_t board_rotation_mdeg;
  CompileAsset *symbol_asset;
  CompileAsset *footprint_asset;
} CompileComponent;

typedef struct CompileNet {
  const char *name;
  const char *net_class;
  uint32_t id;
  size_t endpoint_count;
} CompileNet;

typedef struct CompileNetClass {
  const char *name;
  const char **nets;
  size_t net_count;
  int64_t clearance_nm;
  int64_t track_width_nm;
} CompileNetClass;

typedef struct CompileBoardRule {
  const char *name;
  int64_t value_nm;
} CompileBoardRule;

typedef struct CompileModel {
  const char *name;
  int64_t board_width_nm;
  int64_t board_height_nm;
  uint32_t layers;
  CompileComponent *components;
  size_t component_count;
  CompileNet *nets;
  size_t net_count;
  CompileNetClass *net_classes;
  size_t net_class_count;
  CompileBoardRule *board_rules;
  size_t board_rule_count;
  int64_t board_thickness_nm;
  size_t no_connect_count;
  const char **external_power_nets;
  size_t external_power_count;
  CompileAsset *power_flag;
} CompileModel;

typedef struct TextBuffer {
  char *data;
  size_t length;
  size_t capacity;
  bool failed;
} TextBuffer;

static bool text_eq(const char *a, const char *b) {
  return a && b && strcmp(a, b) == 0;
}

static char *arena_copy(Arena *arena, const char *s) {
  if (!arena || !s)
    return NULL;
  size_t n = strlen(s);
  char *copy = (char *)arena_alloc(arena, n + 1u);
  if (!copy)
    return NULL;
  memcpy(copy, s, n + 1u);
  return copy;
}

static bool text_buffer_reserve(TextBuffer *b, size_t extra) {
  if (!b || extra > SIZE_MAX - b->length - 1u)
    return false;
  size_t required = b->length + extra + 1u;
  if (required <= b->capacity)
    return true;
  size_t cap = b->capacity ? b->capacity : 1024u;
  while (cap < required) {
    if (cap > SIZE_MAX / 2u) {
      cap = required;
      break;
    }
    cap *= 2u;
  }
  char *next = (char *)realloc(b->data, cap);
  if (!next)
    return false;
  b->data = next;
  b->capacity = cap;
  return true;
}

static void text_buffer_add(TextBuffer *b, const char *s) {
  if (!b || !s || b->failed)
    return;
  size_t n = strlen(s);
  if (!text_buffer_reserve(b, n)) {
    b->failed = true;
    return;
  }
  memcpy(b->data + b->length, s, n);
  b->length += n;
  b->data[b->length] = '\0';
}

static void text_buffer_json(TextBuffer *b, const char *s) {
  if (!s)
    s = "";
  text_buffer_add(b, "\"");
  for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
    char escaped[7];
    switch (*p) {
    case '"':
      text_buffer_add(b, "\\\"");
      break;
    case '\\':
      text_buffer_add(b, "\\\\");
      break;
    case '\n':
      text_buffer_add(b, "\\n");
      break;
    case '\r':
      text_buffer_add(b, "\\r");
      break;
    case '\t':
      text_buffer_add(b, "\\t");
      break;
    default:
      if (*p < 0x20u) {
        (void)snprintf(escaped, sizeof(escaped), "\\u%04x", (unsigned)*p);
        text_buffer_add(b, escaped);
      } else {
        char byte[2] = {(char)*p, '\0'};
        text_buffer_add(b, byte);
      }
      break;
    }
  }
  text_buffer_add(b, "\"");
}


static void text_buffer_json_mm(TextBuffer *b, int64_t value_nm) {
  uint64_t magnitude = value_nm < 0 ? (uint64_t)0 - (uint64_t)value_nm
                                    : (uint64_t)value_nm;
  char number[64];
  (void)snprintf(number, sizeof(number), "%s%" PRIu64 ".%06" PRIu64,
                 value_nm < 0 ? "-" : "", magnitude / UINT64_C(1000000),
                 magnitude % UINT64_C(1000000));
  text_buffer_add(b, number);
}

static const char *kicad_rule_name(const char *source_name) {
  static const struct { const char *source; const char *target; } map[] = {
      {"min_clearance_mm", "min_clearance"},
      {"min_track_width_mm", "min_track_width"},
      {"min_via_diameter_mm", "min_via_diameter"},
      {"min_via_annular_width_mm", "min_via_annular_width"},
      {"min_through_hole_diameter_mm", "min_through_hole_diameter"},
      {"min_copper_edge_clearance_mm", "min_copper_edge_clearance"},
      {"min_hole_clearance_mm", "min_hole_clearance"},
      {"min_hole_to_hole_mm", "min_hole_to_hole"},
      {"min_microvia_diameter_mm", "min_microvia_diameter"},
      {"min_microvia_drill_mm", "min_microvia_drill"},
      {"min_silk_clearance_mm", "min_silk_clearance"},
      {"min_text_height_mm", "min_text_height"},
      {"min_silk_line_width_mm", "min_silk_line_width"},
      {"min_groove_width_mm", "min_groove_width"}};
  for (size_t i = 0u; i < sizeof(map) / sizeof(map[0]); ++i)
    if (text_eq(source_name, map[i].source))
      return map[i].target;
  return NULL;
}

static bool make_project_json(const CompileModel *model, const char *filename,
                              char **out_text, size_t *out_length) {
  TextBuffer b = {0};
  if (!model || !filename || !out_text || !out_length)
    return false;
  *out_text = NULL;
  *out_length = 0u;
  text_buffer_add(&b, "{\n  \"meta\": {\"filename\": ");
  text_buffer_json(&b, filename);
  text_buffer_add(&b,
      ", \"version\": 1},\n  \"board\": {\"design_settings\": {"
      "\"meta\": {\"filename\": \"board_design_settings.json\", \"version\": 2},"
      "\"rules\": {");
  for (size_t i = 0u; i < model->board_rule_count; ++i) {
    const char *key = kicad_rule_name(model->board_rules[i].name);
    if (!key) {
      free(b.data);
      return false;
    }
    if (i)
      text_buffer_add(&b, ", ");
    text_buffer_json(&b, key);
    text_buffer_add(&b, ": ");
    text_buffer_json_mm(&b, model->board_rules[i].value_nm);
  }
  text_buffer_add(&b, "}}},\n  \"net_settings\": {\"classes\": [");
  text_buffer_add(&b,
      "{\"name\":\"Default\",\"priority\":2147483647,\"track_width\":0.2,"
      "\"clearance\":0.2,\"via_diameter\":0.6,\"via_drill\":0.3,"
      "\"microvia_diameter\":0.3,\"microvia_drill\":0.1,"
      "\"diff_pair_width\":0.2,\"diff_pair_gap\":0.25,"
      "\"diff_pair_via_gap\":0.25,\"bus_width\":12,\"wire_width\":6,"
      "\"line_style\":0,\"tuning_profile\":\"\","
      "\"pcb_color\":\"rgba(0, 0, 0, 0.000)\","
      "\"schematic_color\":\"rgba(0, 0, 0, 0.000)\"}");
  for (size_t i = 0u; i < model->net_class_count; ++i) {
    const CompileNetClass *nc = &model->net_classes[i];
    text_buffer_add(&b, ", {\"name\":");
    text_buffer_json(&b, nc->name);
    text_buffer_add(&b, ",\"priority\":");
    char priority[32];
    (void)snprintf(priority, sizeof(priority), "%zu", i);
    text_buffer_add(&b, priority);
    text_buffer_add(&b, ",\"track_width\":");
    text_buffer_json_mm(&b, nc->track_width_nm);
    text_buffer_add(&b, ",\"clearance\":");
    text_buffer_json_mm(&b, nc->clearance_nm);
    text_buffer_add(&b,
        ",\"via_diameter\":0.6,\"via_drill\":0.3,"
        "\"microvia_diameter\":0.3,\"microvia_drill\":0.1,"
        "\"diff_pair_width\":0.2,\"diff_pair_gap\":0.25,"
        "\"diff_pair_via_gap\":0.25,\"bus_width\":12,\"wire_width\":6,"
        "\"line_style\":0,\"tuning_profile\":\"\","
        "\"pcb_color\":\"rgba(0, 0, 0, 0.000)\","
        "\"schematic_color\":\"rgba(0, 0, 0, 0.000)\"}");
  }
  text_buffer_add(&b, "], \"netclass_assignments\": {");
  bool first = true;
  for (size_t ni = 0u; ni < model->net_count; ++ni) {
    const CompileNet *net = &model->nets[ni];
    if (!net->net_class)
      continue;
    if (!first)
      text_buffer_add(&b, ", ");
    first = false;
    text_buffer_json(&b, net->name);
    text_buffer_add(&b, ": [");
    text_buffer_json(&b, net->net_class);
    text_buffer_add(&b, "]");
  }
  text_buffer_add(&b, "}, \"netclass_patterns\": [], \"meta\": {\"version\": 5}}}\n");
  if (b.failed || !b.data) {
    free(b.data);
    return false;
  }
  *out_text = b.data;
  *out_length = b.length;
  return true;
}

static ProjectBoardRuleKey project_rule_key(const char *name) {
  if (text_eq(name, "min_clearance_mm")) return PROJECT_BOARD_RULE_MIN_CLEARANCE;
  if (text_eq(name, "min_track_width_mm")) return PROJECT_BOARD_RULE_MIN_TRACK_WIDTH;
  if (text_eq(name, "min_via_diameter_mm")) return PROJECT_BOARD_RULE_MIN_VIA_DIAMETER;
  if (text_eq(name, "min_via_annular_width_mm")) return PROJECT_BOARD_RULE_MIN_VIA_ANNULAR_WIDTH;
  if (text_eq(name, "min_copper_edge_clearance_mm")) return PROJECT_BOARD_RULE_MIN_COPPER_EDGE_CLEARANCE;
  if (text_eq(name, "min_silk_clearance_mm")) return PROJECT_BOARD_RULE_MIN_SILK_CLEARANCE;
  if (text_eq(name, "min_text_height_mm")) return PROJECT_BOARD_RULE_MIN_TEXT_HEIGHT;
  if (text_eq(name, "min_silk_line_width_mm")) return PROJECT_BOARD_RULE_MIN_SILK_LINE_WIDTH;
  return PROJECT_BOARD_RULE_COUNT;
}

static bool verify_project_json_roundtrip(Arena *arena, const char *path,
                                          const CompileModel *model) {
  const unsigned char *raw = NULL;
  size_t raw_length = 0u;
  CopperJsonDocument doc;
  CopperJsonError error;
  if (!arena || !path || !model ||
      fs_read_file_arena(arena, path, &raw, &raw_length) != FS_OK ||
      copper_json_parse(arena, (const char *)raw, raw_length, &doc, &error) !=
          COPPER_JSON_OK)
    return false;
  size_t net_settings = copper_json_object_get(&doc, doc.root, "net_settings");
  size_t assignments = net_settings == COPPER_JSON_NO_TOKEN
      ? COPPER_JSON_NO_TOKEN
      : copper_json_object_get(&doc, net_settings, "netclass_assignments");
  size_t classes = net_settings == COPPER_JSON_NO_TOKEN
      ? COPPER_JSON_NO_TOKEN
      : copper_json_object_get(&doc, net_settings, "classes");
  if (assignments == COPPER_JSON_NO_TOKEN || classes == COPPER_JSON_NO_TOKEN ||
      doc.tokens[assignments].type != COPPER_JSON_OBJECT ||
      doc.tokens[classes].type != COPPER_JSON_ARRAY ||
      doc.tokens[classes].child_count != model->net_class_count + 1u)
    return false;
  for (size_t ni = 0u; ni < model->net_count; ++ni) {
    const CompileNet *net = &model->nets[ni];
    if (!net->net_class)
      continue;
    size_t assigned = copper_json_object_get(&doc, assignments, net->name);
    if (assigned == COPPER_JSON_NO_TOKEN ||
        doc.tokens[assigned].type != COPPER_JSON_ARRAY ||
        doc.tokens[assigned].child_count != 1u)
      return false;
    const char *class_name = NULL;
    if (!copper_json_token_string(&doc, copper_json_array_at(&doc, assigned, 0u),
                                  arena, &class_name) ||
        !text_eq(class_name, net->net_class))
      return false;
  }
  size_t board = copper_json_object_get(&doc, doc.root, "board");
  size_t settings = board == COPPER_JSON_NO_TOKEN ? COPPER_JSON_NO_TOKEN
      : copper_json_object_get(&doc, board, "design_settings");
  size_t rules = settings == COPPER_JSON_NO_TOKEN ? COPPER_JSON_NO_TOKEN
      : copper_json_object_get(&doc, settings, "rules");
  if (rules == COPPER_JSON_NO_TOKEN || doc.tokens[rules].type != COPPER_JSON_OBJECT)
    return false;
  for (size_t ri = 0u; ri < model->board_rule_count; ++ri) {
    const char *key = kicad_rule_name(model->board_rules[ri].name);
    size_t token = key ? copper_json_object_get(&doc, rules, key)
                       : COPPER_JSON_NO_TOKEN;
    int64_t actual = 0;
    if (token == COPPER_JSON_NO_TOKEN ||
        !copper_json_token_scaled_i64(&doc, token, 1000000, &actual) ||
        actual != model->board_rules[ri].value_nm)
      return false;
  }
  ProjectSettingsIR settings_ir;
  ProjectSettingsDiag settings_diag;
  ProjectSettingsStatus parse_status = project_settings_parse(
      arena, (const char *)raw, raw_length, &settings_ir, &settings_diag);
  if (parse_status != PROJECT_SETTINGS_OK ||
      settings_ir.net_class_count != model->net_class_count + 1u ||
      settings_ir.board_rule_count != model->board_rule_count ||
      settings_ir.metadata_version != 1u) {
    fprintf(stderr, "project settings parse failed: status=%d msg=%s classes=%zu expected=%zu rules=%zu expected_rules=%zu meta=%u\n",
            (int)parse_status, settings_diag.message,
            settings_ir.net_class_count, model->net_class_count + 1u,
            settings_ir.board_rule_count, model->board_rule_count,
            settings_ir.metadata_version);
    return false;
  }
  for (size_t ci = 0u; ci < model->net_class_count; ++ci) {
    const CompileNetClass *expected = &model->net_classes[ci];
    bool found = false;
    for (size_t si = 0u; si < settings_ir.net_class_count; ++si) {
      const ProjectNetClassIR *actual = &settings_ir.net_classes[si];
      if (text_eq(actual->name, expected->name)) {
        if (actual->track_width_nm != expected->track_width_nm ||
            actual->clearance_nm != expected->clearance_nm)
          return false;
        found = true;
        break;
      }
    }
    if (!found)
      return false;
  }
  ProjectBoardRuleOverride *overrides = model->board_rule_count
      ? (ProjectBoardRuleOverride *)calloc(model->board_rule_count,
                                           sizeof(*overrides))
      : NULL;
  if (model->board_rule_count && !overrides)
    return false;
  for (size_t ri = 0u; ri < model->board_rule_count; ++ri) {
    overrides[ri].key = project_rule_key(model->board_rules[ri].name);
    overrides[ri].value_nm = model->board_rules[ri].value_nm;
    if (overrides[ri].key == PROJECT_BOARD_RULE_COUNT) {
      free(overrides);
      return false;
    }
  }
  char *validated_project_json = NULL;
  size_t validated_project_length = 0u;
  ProjectSettingsStatus validation_status = project_settings_render_board_rule_overrides(
      (const char *)raw, raw_length, overrides, model->board_rule_count,
      &validated_project_json, &validated_project_length, &settings_diag);
  free(overrides);
  free(validated_project_json);
  if (validation_status != PROJECT_SETTINGS_OK) {
    fprintf(stderr, "project rule override validation failed: status=%d msg=%s\n",
            (int)validation_status, settings_diag.message);
    return false;
  }
  return true;
}

static bool set_node_text(Arena *arena, IRNode *node, IRNodeKind kind,
                          const char *value) {
  if (!arena || !node || !value ||
      (kind != IR_NODE_ATOM && kind != IR_NODE_STRING))
    return false;
  char *copy = arena_copy(arena, value);
  if (!copy)
    return false;
  node->kind = kind;
  node->text = copy;
  node->text_len = strlen(copy);
  node->first_child = NULL;
  node->last_child = NULL;
  return true;
}

static IRNode *new_list(Arena *arena, const char *head) {
  IRNode *list = ir_node_list(arena);
  IRNode *atom = ir_node_atom(arena, head);
  if (!list || !atom || ir_list_append(list, atom) != IR_STATUS_OK)
    return NULL;
  return list;
}

static bool append_node(IRNode *parent, IRNode *child) {
  return parent && child && ir_list_append(parent, child) == IR_STATUS_OK;
}

static bool append_atom(Arena *arena, IRNode *parent, const char *value) {
  return append_node(parent, ir_node_atom(arena, value));
}

static bool append_string(Arena *arena, IRNode *parent, const char *value) {
  return append_node(parent, ir_node_string(arena, value ? value : ""));
}

static IRNode *make_field_atom(Arena *arena, const char *name,
                               const char *value) {
  IRNode *field = new_list(arena, name);
  if (!field || !append_atom(arena, field, value))
    return NULL;
  return field;
}

static IRNode *make_field_string(Arena *arena, const char *name,
                                 const char *value) {
  IRNode *field = new_list(arena, name);
  if (!field || !append_string(arena, field, value))
    return NULL;
  return field;
}

static IRNode *make_angle_atom(Arena *arena, int64_t angle_mdeg) {
  uint64_t magnitude = angle_mdeg < 0 ? (uint64_t)0 - (uint64_t)angle_mdeg
                                      : (uint64_t)angle_mdeg;
  uint64_t whole = magnitude / 1000u;
  uint64_t fraction = magnitude % 1000u;
  char buffer[64];
  if (fraction == 0u) {
    (void)snprintf(buffer, sizeof(buffer), "%s%" PRIu64,
                   angle_mdeg < 0 ? "-" : "", whole);
  } else if (fraction % 100u == 0u) {
    (void)snprintf(buffer, sizeof(buffer), "%s%" PRIu64 ".%u",
                   angle_mdeg < 0 ? "-" : "", whole,
                   (unsigned)(fraction / 100u));
  } else if (fraction % 10u == 0u) {
    (void)snprintf(buffer, sizeof(buffer), "%s%" PRIu64 ".%02u",
                   angle_mdeg < 0 ? "-" : "", whole,
                   (unsigned)(fraction / 10u));
  } else {
    (void)snprintf(buffer, sizeof(buffer), "%s%" PRIu64 ".%03u",
                   angle_mdeg < 0 ? "-" : "", whole, (unsigned)fraction);
  }
  return ir_node_atom(arena, buffer);
}

static IRNode *make_at(Arena *arena, int64_t x_nm, int64_t y_nm,
                       int64_t angle_mdeg) {
  IRNode *at = new_list(arena, "at");
  IRNode *x = ir_node_atom_nm(arena, x_nm);
  IRNode *y = ir_node_atom_nm(arena, y_nm);
  IRNode *angle = make_angle_atom(arena, angle_mdeg);
  if (!at || !x || !y || !angle || !append_node(at, x) || !append_node(at, y) ||
      !append_node(at, angle))
    return NULL;
  return at;
}

/* KiCad's schematic no_connect record has a two-coordinate (at x y)
 * expression. It is not a symbol/text placement and must not carry an angle. */
static IRNode *make_at_xy(Arena *arena, int64_t x_nm, int64_t y_nm) {
  IRNode *at = new_list(arena, "at");
  IRNode *x = ir_node_atom_nm(arena, x_nm);
  IRNode *y = ir_node_atom_nm(arena, y_nm);
  if (!at || !x || !y || !append_node(at, x) || !append_node(at, y))
    return NULL;
  return at;
}

static bool uuid_for(const unsigned char seed[32], const char *label,
                     char out[37]) {
  unsigned char digest[32];
  FsSha256 ctx;
  fs_sha256_init(&ctx);
  fs_sha256_update(&ctx, seed, 32u);
  fs_sha256_update(&ctx, "\0", 1u);
  fs_sha256_update(&ctx, label, strlen(label));
  fs_sha256_final(&ctx, digest);
  digest[6] = (unsigned char)((digest[6] & 0x0fu) | 0x80u);
  digest[8] = (unsigned char)((digest[8] & 0x3fu) | 0x80u);
  (void)snprintf(
      out, 37u,
      "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
      digest[0], digest[1], digest[2], digest[3], digest[4], digest[5],
      digest[6], digest[7], digest[8], digest[9], digest[10], digest[11],
      digest[12], digest[13], digest[14], digest[15]);
  return true;
}

static bool add_uuid_field(Arena *arena, IRNode *parent,
                           const unsigned char seed[32], const char *label) {
  char uuid[37];
  (void)uuid_for(seed, label, uuid);
  IRNode *field = make_field_string(arena, "uuid", uuid);
  return field && append_node(parent, field);
}

static IRNode *make_property(Arena *arena, const char *name, const char *value,
                             int64_t x_nm, int64_t y_nm, int64_t angle_mdeg,
                             const char *layer, const unsigned char seed[32],
                             const char *uuid_label, bool hidden) {
  IRNode *property = new_list(arena, "property");
  IRNode *at = make_at(arena, x_nm, y_nm, angle_mdeg);
  IRNode *effects = new_list(arena, "effects");
  IRNode *font = new_list(arena, "font");
  IRNode *size = new_list(arena, "size");
  if (!property || !append_string(arena, property, name) ||
      !append_string(arena, property, value) || !at || !effects || !font ||
      !size || !append_atom(arena, size, "1.0") ||
      !append_atom(arena, size, "1.0") || !append_node(font, size) ||
      !append_node(effects, font))
    return NULL;
  if (hidden) {
    if (!append_atom(arena, effects, "hide"))
      return NULL;
  }
  if (!append_node(property, at) || !append_node(property, effects))
    return NULL;
  if (layer) {
    IRNode *layer_node = make_field_string(arena, "layer", layer);
    if (!layer_node || !append_node(property, layer_node))
      return NULL;
  }
  if (seed && uuid_label) {
    if (!add_uuid_field(arena, property, seed, uuid_label))
      return NULL;
  }
  return property;
}

static const char *json_string(const CopperJsonDocument *doc, size_t object,
                               const char *key, Arena *arena) {
  size_t token = copper_json_object_get(doc, object, key);
  const char *out = NULL;
  if (token == COPPER_JSON_NO_TOKEN ||
      !copper_json_token_string(doc, token, arena, &out))
    return NULL;
  return out;
}

static bool json_scaled(const CopperJsonDocument *doc, size_t object,
                        const char *key, int64_t scale, int64_t *out,
                        bool required) {
  size_t token = copper_json_object_get(doc, object, key);
  if (token == COPPER_JSON_NO_TOKEN)
    return !required;
  return copper_json_token_scaled_i64(doc, token, scale, out);
}

static bool json_i64(const CopperJsonDocument *doc, size_t object,
                     const char *key, int64_t *out, bool required) {
  size_t token = copper_json_object_get(doc, object, key);
  if (token == COPPER_JSON_NO_TOKEN)
    return !required;
  return copper_json_token_i64(doc, token, out);
}

static bool json_string_optional(const CopperJsonDocument *doc, size_t object,
                                 const char *key, Arena *arena,
                                 const char **out) {
  size_t token = copper_json_object_get(doc, object, key);
  if (token == COPPER_JSON_NO_TOKEN) {
    *out = NULL;
    return true;
  }
  if (doc->tokens[token].type == COPPER_JSON_NULL) {
    *out = NULL;
    return true;
  }
  return copper_json_token_string(doc, token, arena, out);
}

static bool split_lib_id(Arena *arena, const char *id, const char **nickname,
                         const char **entry) {
  if (!id || !nickname || !entry)
    return false;
  const char *colon = strchr(id, ':');
  if (!colon || colon == id || strchr(colon + 1, ':') || colon[1] == '\0')
    return false;
  size_t n = (size_t)(colon - id);
  size_t e = strlen(colon + 1);
  if (e && colon[1 + e - 1u] == '.')
    --e;
  if (n > 127u || e == 0u || e > 255u)
    return false;
  for (size_t i = 0; i < n; ++i) {
    char c = id[i];
    if (!(c == '_' || c == '-' || c == '.' || (c >= 'A' && c <= 'Z') ||
          (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')))
      return false;
    if (c == '.' && i + 1u < n && id[i + 1u] == '.')
      return false;
  }
  for (size_t i = 0; i < e; ++i) {
    char c = colon[1 + i];
    if (!(c == '_' || c == '-' || c == '.' || (c >= 'A' && c <= 'Z') ||
          (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+'))
      return false;
    if (c == '.' && i + 1u < e && colon[2 + i] == '.')
      return false;
  }
  char *nick_copy = (char *)arena_alloc(arena, n + 1u);
  char *entry_copy = (char *)arena_alloc(arena, e + 1u);
  if (!nick_copy || !entry_copy)
    return false;
  memcpy(nick_copy, id, n);
  nick_copy[n] = '\0';
  memcpy(entry_copy, colon + 1, e);
  entry_copy[e] = '\0';
  *nickname = nick_copy;
  *entry = entry_copy;
  return true;
}

static bool parse_mdeg(const IRNode *node, int64_t *out) {
  if (!node || !out)
    return false;
  const char *s = node->text;
  if (!s || node->kind != IR_NODE_ATOM || !*s)
    return false;
  bool neg = false;
  if (*s == '-' || *s == '+') {
    neg = *s == '-';
    ++s;
  }
  if (!*s)
    return false;
  uint64_t whole = 0, frac = 0;
  unsigned digits = 0;
  while (*s >= '0' && *s <= '9') {
    unsigned d = (unsigned)(*s++ - '0');
    if (whole > (UINT64_MAX - d) / 10u)
      return false;
    whole = whole * 10u + d;
  }
  if (*s == '.') {
    ++s;
    while (*s >= '0' && *s <= '9') {
      if (digits >= 3u && *s != '0')
        return false;
      if (digits < 3u)
        frac = frac * 10u + (unsigned)(*s - '0');
      ++digits;
      ++s;
    }
  }
  if (*s != '\0' || whole > (uint64_t)INT64_MAX / 1000u)
    return false;
  while (digits < 3u) {
    frac *= 10u;
    ++digits;
  }
  uint64_t magnitude = whole * 1000u + frac;
  if (magnitude > (uint64_t)INT64_MAX)
    return false;
  *out = neg ? -(int64_t)magnitude : (int64_t)magnitude;
  return true;
}

static bool read_asset_ir(Arena *arena, const char *path, IRNode **out_root) {
  IRError error = {0};
  IRNode *root = ir_parse_file(arena, path, &error);
  if (!root)
    return false;
  *out_root = root;
  return true;
}

static bool pin_info_append(Arena *arena, SymbolPinInfo *pins, size_t capacity,
                            size_t *count, const IRNode *pin_node) {
  const IRNode *num = ir_list_find(pin_node, "number");
  const IRNode *at = ir_list_find(pin_node, "at");
  const IRNode *number_node = ir_child_at(num, 1);
  const IRNode *name_node = ir_child_at(ir_list_find(pin_node, "name"), 1);
  const IRNode *pin_type_node = ir_child_at(pin_node, 1);
  const IRNode *x_node = ir_child_at(at, 1);
  const IRNode *y_node = ir_child_at(at, 2);
  const IRNode *angle_node = ir_child_at(at, 3);
  int64_t x = 0, y = 0, angle = 0;
  if (!number_node || !number_node->text || !x_node || !y_node ||
      ir_atom_to_nm(x_node, &x) != IR_STATUS_OK ||
      ir_atom_to_nm(y_node, &y) != IR_STATUS_OK ||
      !parse_mdeg(angle_node, &angle))
    return false;
  for (size_t i = 0; i < *count; ++i) {
    if (strcmp(pins[i].number, number_node->text) == 0) {
      if (pins[i].x_nm != x || pins[i].y_nm != y || pins[i].angle_mdeg != angle)
        return false;
      return true;
    }
  }
  if (*count >= capacity)
    return false;
  pins[*count].number = arena_copy(arena, number_node->text);
  pins[*count].name =
      arena_copy(arena, name_node && name_node->text ? name_node->text : "");
  pins[*count].electrical_type = arena_copy(
      arena,
      pin_type_node && pin_type_node->text ? pin_type_node->text : "unknown");
  if (!pins[*count].number || !pins[*count].name ||
      !pins[*count].electrical_type)
    return false;
  pins[*count].x_nm = x;
  pins[*count].y_nm = y;
  pins[*count].angle_mdeg = angle;
  ++*count;
  return true;
}

static bool walk_symbol_pins(Arena *arena, const IRNode *node,
                             SymbolPinInfo *pins, size_t capacity,
                             size_t *count, bool root_symbol) {
  if (!node || node->kind != IR_NODE_LIST)
    return true;
  const IRNode *head = ir_child_at(node, 0);
  if (head && head->text && strcmp(head->text, "pin") == 0)
    return pin_info_append(arena, pins, capacity, count, node);
  if (!root_symbol && head && head->text && strcmp(head->text, "symbol") == 0) {
    const IRNode *name = ir_child_at(node, 1);
    if (name && name->text) {
      const char *last = strrchr(name->text, '_');
      if (last && last > name->text) {
        const char *middle = last - 1;
        while (middle > name->text && middle[-1] >= '0' && middle[-1] <= '9')
          --middle;
        if (middle > name->text && middle[-1] == '_') {
          uint64_t unit = 0;
          for (const char *p = middle; p < last - 1; ++p) {
            if (*p < '0' || *p > '9') {
              unit = 0;
              break;
            }
            unit = unit * 10u + (uint64_t)(*p - '0');
          }
          if (unit > 1u)
            return false;
        }
      }
    }
  }
  for (const IRNode *child = node->first_child; child; child = child->next)
    if (!walk_symbol_pins(arena, child, pins, capacity, count, false))
      return false;
  return true;
}

static bool load_symbol_asset(Arena *arena, const char *root_path,
                              const char *lib_id, CompileAsset *asset) {
  const char *nickname = NULL, *entry = NULL;
  char path[COMPILER_PATH_CAP];
  if (!split_lib_id(arena, lib_id, &nickname, &entry))
    return false;
  char filename[320];
  if (snprintf(filename, sizeof(filename), "%s.kicad_sym", nickname) < 0 ||
      fs_path_join(path, sizeof(path), root_path, filename) != FS_OK)
    return false;
  IRNode *library = NULL;
  if (!read_asset_ir(arena, path, &library))
    return false;
  const IRNode *head = ir_child_at(library, 0);
  if (!head || !text_eq(head->text, "kicad_symbol_lib"))
    return false;
  const IRNode *definition_const = ir_list_find_named(library, "symbol", entry);
  if (!definition_const)
    return false;
  if (ir_list_find(definition_const, "extends"))
    return false;
  SymbolPinInfo *pins = (SymbolPinInfo *)arena_alloc_array(arena, sizeof(*pins),
                                                           COMPILER_MAX_PINS);
  if (!pins)
    return false;
  memset(pins, 0, sizeof(*pins) * COMPILER_MAX_PINS);
  size_t pin_count = 0;
  if (!walk_symbol_pins(arena, definition_const, pins, COMPILER_MAX_PINS,
                        &pin_count, true) ||
      pin_count == 0u)
    return false;
  asset->lib_id = arena_copy(arena, lib_id);
  asset->nickname = nickname;
  asset->entry = entry;
  asset->root = library;
  asset->definition = (IRNode *)definition_const;
  asset->symbol_pins = pins;
  asset->symbol_pin_count = pin_count;
  return asset->lib_id != NULL;
}

static bool load_footprint_asset(Arena *arena, const char *root_path,
                                 const char *lib_id, CompileAsset *asset) {
  const char *nickname = NULL, *entry = NULL;
  char library_dir[COMPILER_PATH_CAP], path[COMPILER_PATH_CAP];
  char filename[320];
  if (!split_lib_id(arena, lib_id, &nickname, &entry))
    return false;
  if (snprintf(filename, sizeof(filename), "%s.pretty", nickname) < 0 ||
      fs_path_join(library_dir, sizeof(library_dir), root_path, filename) !=
          FS_OK)
    return false;
  if (snprintf(filename, sizeof(filename), "%s.kicad_mod", entry) < 0 ||
      fs_path_join(path, sizeof(path), library_dir, filename) != FS_OK)
    return false;
  IRNode *footprint = NULL;
  if (!read_asset_ir(arena, path, &footprint))
    return false;
  const IRNode *head = ir_child_at(footprint, 0);
  if (!head || !text_eq(head->text, "footprint") ||
      !ir_list_find(footprint, "version"))
    return false;
  size_t count = 0;
  for (const IRNode *child = footprint->first_child; child;
       child = child->next) {
    const IRNode *h = ir_child_at(child, 0);
    if (h && text_eq(h->text, "pad"))
      ++count;
  }
  if (count == 0u || count > COMPILER_MAX_PINS)
    return false;
  const char **pads =
      (const char **)arena_alloc_array(arena, sizeof(*pads), count);
  if (!pads)
    return false;
  size_t index = 0;
  for (const IRNode *child = footprint->first_child; child;
       child = child->next) {
    const IRNode *h = ir_child_at(child, 0);
    if (!h || !text_eq(h->text, "pad"))
      continue;
    const IRNode *number = ir_child_at(child, 1);
    if (!number || !number->text)
      return false;
    for (size_t j = 0; j < index; ++j)
      if (strcmp(pads[j], number->text) == 0)
        return false;
    pads[index] = arena_copy(arena, number->text);
    if (!pads[index])
      return false;
    ++index;
  }
  asset->lib_id = arena_copy(arena, lib_id);
  asset->nickname = nickname;
  asset->entry = entry;
  asset->root = footprint;
  asset->definition = footprint;
  asset->footprint_pads = pads;
  asset->footprint_pad_count = count;
  return asset->lib_id != NULL;
}

static CompileAsset *asset_find(CompileAsset *assets, size_t count,
                                const char *lib_id) {
  for (size_t i = 0; i < count; ++i)
    if (assets[i].lib_id && strcmp(assets[i].lib_id, lib_id) == 0)
      return &assets[i];
  return NULL;
}

static bool compile_parse_intent(Arena *arena, const char *json,
                                 size_t json_length, uint32_t max_components,
                                 CompileModel *model,
                                 CopperJsonDocument *doc_out) {
  CopperJsonDocument doc;
  CopperJsonError error = {0};
  if (copper_json_parse(arena, json, json_length, &doc, &error) !=
      COPPER_JSON_OK)
    return false;
  if (doc.tokens[doc.root].type != COPPER_JSON_OBJECT)
    return false;
  const char *schema = json_string(&doc, doc.root, "schema", arena);
  int64_t version = 0;
  if (!text_eq(schema, "copper.design-intent") ||
      !json_i64(&doc, doc.root, "schema_version", &version, true) ||
      version != 1)
    return false;
  size_t project = copper_json_object_get(&doc, doc.root, "project");
  if (project == COPPER_JSON_NO_TOKEN ||
      doc.tokens[project].type != COPPER_JSON_OBJECT)
    return false;
  const char *name = json_string(&doc, project, "name", arena);
  if (!name ||
      !((name[0] >= 'A' && name[0] <= 'Z') ||
        (name[0] >= 'a' && name[0] <= 'z')) ||
      strlen(name) > 64u)
    return false;
  for (const char *p = name; *p; ++p)
    if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
          (*p >= '0' && *p <= '9') || *p == '_' || *p == '-'))
      return false;
  model->name = name;
  size_t board = copper_json_object_get(&doc, project, "board");
  if (board != COPPER_JSON_NO_TOKEN) {
    if (doc.tokens[board].type != COPPER_JSON_OBJECT ||
        !json_scaled(&doc, board, "width_mm", 1000000, &model->board_width_nm,
                     false) ||
        !json_scaled(&doc, board, "height_mm", 1000000, &model->board_height_nm,
                     false) ||
        !json_i64(&doc, board, "layers", &version, false))
      return false;
    if (version != 0)
      model->layers = (uint32_t)version;
  }
  if (model->board_width_nm == 0)
    model->board_width_nm = INT64_C(50000000);
  if (model->board_height_nm == 0)
    model->board_height_nm = INT64_C(35000000);
  if (model->layers == 0)
    model->layers = 2u;
  model->board_thickness_nm = INT64_C(1600000);
  if (board != COPPER_JSON_NO_TOKEN &&
      !json_scaled(&doc, board, "thickness_mm", 1000000,
                   &model->board_thickness_nm, false))
    return false;
  if (model->board_thickness_nm < INT64_C(500000) ||
      model->board_thickness_nm > INT64_C(5000000) ||
      model->board_width_nm < INT64_C(20000000) ||
      model->board_width_nm > INT64_C(300000000) ||
      model->board_height_nm < INT64_C(15000000) ||
      model->board_height_nm > INT64_C(300000000) || model->layers != 2u)
    return false;

  size_t components = copper_json_object_get(&doc, doc.root, "components");
  if (components == COPPER_JSON_NO_TOKEN ||
      doc.tokens[components].type != COPPER_JSON_ARRAY ||
      doc.tokens[components].child_count == 0u ||
      doc.tokens[components].child_count > max_components)
    return false;
  model->component_count = doc.tokens[components].child_count;
  model->components = (CompileComponent *)arena_alloc_array(
      arena, sizeof(*model->components), model->component_count);
  if (!model->components)
    return false;
  memset(model->components, 0,
         sizeof(*model->components) * model->component_count);

  size_t net_capacity = 0;
  for (size_t i = 0; i < model->component_count; ++i) {
    size_t ct = copper_json_array_at(&doc, components, i);
    CompileComponent *component = &model->components[i];
    if (ct == COPPER_JSON_NO_TOKEN || doc.tokens[ct].type != COPPER_JSON_OBJECT)
      return false;
    component->reference = json_string(&doc, ct, "reference", arena);
    component->value = json_string(&doc, ct, "value", arena);
    component->symbol_id = json_string(&doc, ct, "symbol_id", arena);
    component->footprint_id = json_string(&doc, ct, "footprint_id", arena);
    if (!component->reference || !component->value || !component->symbol_id ||
        !component->footprint_id || !component->reference[0] ||
        !component->value[0] || strlen(component->reference) > 96u ||
        !json_string_optional(&doc, ct, "part_id", arena, &component->part_id) ||
        !json_string_optional(&doc, ct, "manufacturer", arena, &component->manufacturer) ||
        !json_string_optional(&doc, ct, "mpn", arena, &component->mpn) ||
        !json_string_optional(&doc, ct, "lcsc_id", arena, &component->lcsc_id) ||
        !json_string_optional(&doc, ct, "datasheet", arena, &component->datasheet) ||
        !json_string_optional(&doc, ct, "identity_status", arena, &component->identity_status) ||
        !json_string_optional(&doc, ct, "identity_source_url", arena, &component->identity_source_url) ||
        !json_string_optional(&doc, ct, "identity_source_document", arena, &component->identity_source_document) ||
        !json_string_optional(&doc, ct, "identity_verified_by", arena, &component->identity_verified_by) ||
        !json_string_optional(&doc, ct, "identity_verified_on", arena, &component->identity_verified_on) ||
        !json_string_optional(&doc, ct, "simulation_model_id", arena, &component->simulation_model_id))
      return false;
    if (component->identity_status &&
        !text_eq(component->identity_status, "VERIFIED") &&
        !text_eq(component->identity_status, "UNVERIFIED"))
      return false;
    if (text_eq(component->identity_status, "VERIFIED") &&
        (!component->identity_source_url || !component->identity_source_document ||
         !component->identity_verified_by || !component->identity_verified_on))
      return false;
    for (const char *p = component->reference; *p; ++p)
      if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')))
        return false;
    for (size_t j = 0; j < i; ++j)
      if (strcmp(model->components[j].reference, component->reference) == 0)
        return false;
    size_t pins = copper_json_object_get(&doc, ct, "pins");
    if (pins == COPPER_JSON_NO_TOKEN ||
        doc.tokens[pins].type != COPPER_JSON_ARRAY ||
        doc.tokens[pins].child_count == 0u ||
        doc.tokens[pins].child_count > COMPILER_MAX_PINS)
      return false;
    component->pin_count = doc.tokens[pins].child_count;
    component->pins = (CompilePin *)arena_alloc_array(
        arena, sizeof(*component->pins), component->pin_count);
    if (!component->pins)
      return false;
    memset(component->pins, 0, sizeof(*component->pins) * component->pin_count);
    for (size_t j = 0; j < component->pin_count; ++j) {
      size_t pt = copper_json_array_at(&doc, pins, j);
      CompilePin *pin = &component->pins[j];
      if (pt == COPPER_JSON_NO_TOKEN ||
          doc.tokens[pt].type != COPPER_JSON_OBJECT)
        return false;
      pin->symbol_pin = json_string(&doc, pt, "symbol_pin", arena);
      pin->pad = json_string(&doc, pt, "pad", arena);
      if (!pin->symbol_pin || !pin->pad || !pin->symbol_pin[0] ||
          !pin->pad[0] || strlen(pin->symbol_pin) > 96u ||
          strlen(pin->pad) > 96u)
        return false;
      if (!json_string_optional(&doc, pt, "net", arena, &pin->net) ||
          (pin->net && !pin->net[0]))
        return false;
      for (size_t k = 0; k < j; ++k)
        if (strcmp(component->pins[k].symbol_pin, pin->symbol_pin) == 0 ||
            strcmp(component->pins[k].pad, pin->pad) == 0)
          return false;
      if (pin->net)
        ++net_capacity;
      else
        ++model->no_connect_count;
    }
    size_t pos = copper_json_object_get(&doc, ct, "position");
    if (pos != COPPER_JSON_NO_TOKEN) {
      if (doc.tokens[pos].type != COPPER_JSON_OBJECT ||
          !json_scaled(&doc, pos, "x_mm", 1000000, &component->board_x_nm,
                       false) ||
          !json_scaled(&doc, pos, "y_mm", 1000000, &component->board_y_nm,
                       false) ||
          !json_scaled(&doc, pos, "rotation_deg", 1000,
                       &component->board_rotation_mdeg, false))
        return false;
    }
  }
  if (net_capacity) {
    const char **names =
        (const char **)arena_alloc_array(arena, sizeof(*names), net_capacity);
    if (!names)
      return false;
    size_t name_count = 0;
    for (size_t i = 0; i < model->component_count; ++i)
      for (size_t j = 0; j < model->components[i].pin_count; ++j) {
        const char *net = model->components[i].pins[j].net;
        if (!net || !net[0])
          continue;
        bool found = false;
        for (size_t k = 0; k < name_count; ++k)
          if (strcmp(names[k], net) == 0) {
            found = true;
            break;
          }
        if (!found)
          names[name_count++] = net;
      }
    for (size_t i = 1; i < name_count; ++i) {
      const char *value = names[i];
      size_t j = i;
      while (j > 0u && strcmp(names[j - 1u], value) > 0) {
        names[j] = names[j - 1u];
        --j;
      }
      names[j] = value;
    }
    model->nets = (CompileNet *)arena_alloc_array(arena, sizeof(*model->nets),
                                                  name_count);
    if (name_count && !model->nets)
      return false;
    model->net_count = name_count;
    for (size_t i = 0; i < name_count; ++i) {
      model->nets[i].name = names[i];
      model->nets[i].net_class = NULL;
      model->nets[i].id = (uint32_t)i + 1u;
      model->nets[i].endpoint_count = 0u;
      for (size_t c = 0; c < model->component_count; ++c)
        for (size_t p = 0; p < model->components[c].pin_count; ++p)
          if (model->components[c].pins[p].net &&
              strcmp(model->components[c].pins[p].net, names[i]) == 0)
            ++model->nets[i].endpoint_count;
      if (model->nets[i].endpoint_count < 2u)
        return false;
    }
  }
  size_t power = copper_json_object_get(&doc, project, "external_power_nets");
  if (power != COPPER_JSON_NO_TOKEN) {
    if (doc.tokens[power].type != COPPER_JSON_ARRAY ||
        doc.tokens[power].child_count > 6u) return false;
    model->external_power_nets = arena_alloc_array(arena, sizeof(const char *), 6u);
    if (!model->external_power_nets) return false;
    for (size_t i=0;i<doc.tokens[power].child_count;++i) {
      const char *name_power=NULL;
      if (!copper_json_token_string(&doc,copper_json_array_at(&doc,power,i),arena,&name_power)) return false;
      bool found=false;
      for (size_t j=0;j<model->net_count;++j) if (text_eq(name_power,model->nets[j].name)) found=true;
      if (!found) return false;
      for (size_t j=0;j<model->external_power_count;++j) if (text_eq(name_power,model->external_power_nets[j])) return false;
      size_t j=model->external_power_count++;
      while(j && strcmp(model->external_power_nets[j-1],name_power)>0){model->external_power_nets[j]=model->external_power_nets[j-1];--j;}
      model->external_power_nets[j]=name_power;
    }
  }
  /* Compiler-v1 now carries explicit R3 net-class membership and the
   * supported subset of board fabrication constraints into KiCad project
   * settings.  Unknown fields remain outside this bounded projection. */
  size_t net_classes = copper_json_object_get(&doc, project, "net_classes");
  if (net_classes != COPPER_JSON_NO_TOKEN) {
    if (doc.tokens[net_classes].type != COPPER_JSON_ARRAY)
      return false;
    model->net_class_count = doc.tokens[net_classes].child_count;
    if (model->net_class_count > model->net_count)
      return false;
    model->net_classes = model->net_class_count
        ? (CompileNetClass *)arena_alloc_array(
              arena, sizeof(*model->net_classes), model->net_class_count)
        : NULL;
    if (model->net_class_count && !model->net_classes)
      return false;
    if (model->net_class_count)
      memset(model->net_classes, 0,
             sizeof(*model->net_classes) * model->net_class_count);
    for (size_t ci = 0u; ci < model->net_class_count; ++ci) {
      size_t ct = copper_json_array_at(&doc, net_classes, ci);
      CompileNetClass *nc = &model->net_classes[ci];
      size_t net_array;
      if (ct == COPPER_JSON_NO_TOKEN ||
          doc.tokens[ct].type != COPPER_JSON_OBJECT)
        return false;
      nc->name = json_string(&doc, ct, "name", arena);
      net_array = copper_json_object_get(&doc, ct, "nets");
      if (!nc->name || !nc->name[0] || text_eq(nc->name, "Default") ||
          net_array == COPPER_JSON_NO_TOKEN ||
          doc.tokens[net_array].type != COPPER_JSON_ARRAY ||
          doc.tokens[net_array].child_count == 0u ||
          doc.tokens[net_array].child_count > model->net_count ||
          !json_scaled(&doc, ct, "clearance_mm", 1000000,
                       &nc->clearance_nm, false) ||
          !json_scaled(&doc, ct, "track_width_mm", 1000000,
                       &nc->track_width_nm, false) ||
          nc->clearance_nm < 0 || nc->track_width_nm < 0)
        return false;
      for (size_t prior = 0u; prior < ci; ++prior)
        if (text_eq(model->net_classes[prior].name, nc->name))
          return false;
      nc->net_count = doc.tokens[net_array].child_count;
      nc->nets = (const char **)arena_alloc_array(
          arena, sizeof(*nc->nets), nc->net_count);
      if (!nc->nets)
        return false;
      for (size_t ni = 0u; ni < nc->net_count; ++ni) {
        size_t nt = copper_json_array_at(&doc, net_array, ni);
        const char *net_name = NULL;
        if (nt == COPPER_JSON_NO_TOKEN ||
            !copper_json_token_string(&doc, nt, arena, &net_name) ||
            !net_name || !net_name[0])
          return false;
        CompileNet *found = NULL;
        for (size_t mi = 0u; mi < model->net_count; ++mi)
          if (text_eq(model->nets[mi].name, net_name)) {
            found = &model->nets[mi];
            break;
          }
        if (!found || found->net_class)
          return false; /* no unknown nets or conflicting class membership */
        for (size_t prior = 0u; prior < ni; ++prior)
          if (text_eq(nc->nets[prior], net_name))
            return false;
        nc->nets[ni] = net_name;
        found->net_class = nc->name;
      }
    }
  }

  size_t board_rules = copper_json_object_get(&doc, project, "board_rules");
  if (board_rules != COPPER_JSON_NO_TOKEN) {
    static const char *const allowed[] = {
        "min_clearance_mm", "min_track_width_mm", "min_via_diameter_mm",
        "min_via_annular_width_mm", "min_through_hole_diameter_mm",
        "min_copper_edge_clearance_mm", "min_hole_clearance_mm",
        "min_hole_to_hole_mm", "min_microvia_diameter_mm",
        "min_microvia_drill_mm", "min_silk_clearance_mm",
        "min_text_height_mm", "min_silk_line_width_mm", "min_groove_width_mm"};
    if (doc.tokens[board_rules].type != COPPER_JSON_OBJECT)
      return false;
    size_t count = 0u;
    for (size_t ai = 0u; ai < sizeof(allowed) / sizeof(allowed[0]); ++ai)
      if (copper_json_object_get(&doc, board_rules, allowed[ai]) !=
          COPPER_JSON_NO_TOKEN)
        ++count;
    model->board_rules = count
        ? (CompileBoardRule *)arena_alloc_array(
              arena, sizeof(*model->board_rules), count)
        : NULL;
    if (count && !model->board_rules)
      return false;
    if (count)
      memset(model->board_rules, 0, sizeof(*model->board_rules) * count);
    for (size_t ai = 0u, ri = 0u;
         ai < sizeof(allowed) / sizeof(allowed[0]); ++ai) {
      size_t token = copper_json_object_get(&doc, board_rules, allowed[ai]);
      int64_t value_nm = 0;
      if (token == COPPER_JSON_NO_TOKEN)
        continue;
      if (!copper_json_token_scaled_i64(&doc, token, 1000000, &value_nm) ||
          value_nm < 0 || value_nm > INT64_C(100000000))
        return false;
      model->board_rules[ri].name = allowed[ai];
      model->board_rules[ri].value_nm = value_nm;
      ++ri;
    }
    model->board_rule_count = count;
  }
  if (doc_out)
    *doc_out = doc;
  return true;
}

static int component_order(const void *a, const void *b) {
  return strcmp(((const CompileComponent *)a)->reference,
                ((const CompileComponent *)b)->reference);
}

static int pin_order(const void *a, const void *b) {
  return strcmp(((const CompilePin *)a)->symbol_pin,
                ((const CompilePin *)b)->symbol_pin);
}

static void canonical_u64(FsSha256 *ctx, uint64_t v) {
  unsigned char bytes[8];
  for (unsigned i = 0; i < 8u; ++i)
    bytes[7u - i] = (unsigned char)(v >> (i * 8u));
  fs_sha256_update(ctx, bytes, sizeof(bytes));
}

static void canonical_text(FsSha256 *ctx, const char *v) {
  if (!v) {
    canonical_u64(ctx, UINT64_MAX);
    return;
  }
  size_t n = strlen(v);
  canonical_u64(ctx, (uint64_t)n);
  fs_sha256_update(ctx, v, n);
}

static bool canonical_ir_digest(const IRNode *root, unsigned char digest[32]) {
  IRWriteOptions opts = ir_write_options_default();
  opts.pretty = false;
  opts.final_newline = false;
  char *text = NULL;
  size_t n = 0;
  Arena scratch;
  arena_init(&scratch, 65536u);
  const IRNode *standalone =
      root && root->parent ? ir_node_clone(&scratch, root, NULL) : root;
  bool ok = standalone &&
            ir_to_string(standalone, &opts, &text, &n, NULL) == IR_STATUS_OK;
  if (ok)
    fs_sha256_digest(text, n, digest);
  ir_string_free(text);
  arena_destroy(&scratch);
  return ok;
}

static bool canonical_design_digest(const CompileModel *m,
                                    unsigned char digest[32]) {
  FsSha256 ctx;
  fs_sha256_init(&ctx);
  canonical_text(&ctx, "COPPER-COMPILER-DESIGN-V1");
  canonical_text(&ctx, m->name);
  canonical_u64(&ctx, (uint64_t)m->board_width_nm);
  canonical_u64(&ctx, (uint64_t)m->board_height_nm);
  canonical_u64(&ctx, m->layers);
  canonical_u64(&ctx, (uint64_t)m->board_thickness_nm);
  canonical_u64(&ctx, m->net_count);
  for (size_t ni = 0u; ni < m->net_count; ++ni) {
    canonical_text(&ctx, m->nets[ni].name);
    canonical_text(&ctx, m->nets[ni].net_class);
  }
  canonical_u64(&ctx, m->net_class_count);
  for (size_t ci = 0u; ci < m->net_class_count; ++ci) {
    canonical_text(&ctx, m->net_classes[ci].name);
    canonical_u64(&ctx, (uint64_t)m->net_classes[ci].clearance_nm);
    canonical_u64(&ctx, (uint64_t)m->net_classes[ci].track_width_nm);
  }
  canonical_u64(&ctx, m->board_rule_count);
  for (size_t ri = 0u; ri < m->board_rule_count; ++ri) {
    canonical_text(&ctx, m->board_rules[ri].name);
    canonical_u64(&ctx, (uint64_t)m->board_rules[ri].value_nm);
  }
  canonical_u64(&ctx, m->component_count);
  for (size_t i = 0; i < m->component_count; ++i) {
    const CompileComponent *c = &m->components[i];
    unsigned char asset[32];
    canonical_text(&ctx, c->reference);
    canonical_text(&ctx, c->value);
    canonical_text(&ctx, c->symbol_id);
    canonical_text(&ctx, c->footprint_id);
    canonical_text(&ctx, c->part_id);
    canonical_text(&ctx, c->manufacturer);
    canonical_text(&ctx, c->mpn);
    canonical_text(&ctx, c->lcsc_id);
    canonical_text(&ctx, c->datasheet);
    canonical_text(&ctx, c->identity_status);
    canonical_text(&ctx, c->identity_source_url);
    canonical_text(&ctx, c->identity_source_document);
    canonical_text(&ctx, c->identity_verified_by);
    canonical_text(&ctx, c->identity_verified_on);
    canonical_text(&ctx, c->simulation_model_id);
    canonical_u64(&ctx, (uint64_t)c->board_x_nm);
    canonical_u64(&ctx, (uint64_t)c->board_y_nm);
    canonical_u64(&ctx, (uint64_t)c->board_rotation_mdeg);
    canonical_u64(&ctx, c->pin_count);
    for (size_t j = 0; j < c->pin_count; ++j) {
      canonical_text(&ctx, c->pins[j].symbol_pin);
      canonical_text(&ctx, c->pins[j].pad);
      canonical_text(&ctx, c->pins[j].net);
    }
    if (!canonical_ir_digest(c->symbol_asset->definition, asset))
      return false;
    fs_sha256_update(&ctx, asset, sizeof(asset));
    if (!canonical_ir_digest(c->footprint_asset->definition, asset))
      return false;
    fs_sha256_update(&ctx, asset, sizeof(asset));
  }
  if (m->external_power_count) {
    unsigned char asset[32];
    canonical_text(&ctx,"external_power_nets");
    canonical_u64(&ctx,m->external_power_count);
    for(size_t i=0;i<m->external_power_count;++i) canonical_text(&ctx,m->external_power_nets[i]);
    if(!m->power_flag || !canonical_ir_digest(m->power_flag->definition,asset)) return false;
    fs_sha256_update(&ctx,asset,sizeof(asset));
  }
  fs_sha256_final(&ctx, digest);
  return true;
}

static const CompileNet *find_net(const CompileModel *model, const char *name) {
  if (!name)
    return NULL;
  for (size_t i = 0; i < model->net_count; ++i)
    if (strcmp(model->nets[i].name, name) == 0)
      return &model->nets[i];
  return NULL;
}

/* KiCad stores root-sheet nets on the board with a leading "/" hierarchy
 * prefix. Keep Copper's design-intent names unqualified internally. */
static const char *root_sheet_net_name(Arena *arena, const char *net_name) {
  if (!arena || !net_name || !net_name[0])
    return NULL;
  size_t length = strlen(net_name);
  if (length > SIZE_MAX - 2u)
    return NULL;
  char *qualified = (char *)arena_alloc(arena, length + 2u);
  if (!qualified)
    return NULL;
  qualified[0] = '/';
  memcpy(qualified + 1u, net_name, length + 1u);
  return qualified;
}

static const CompilePin *find_pin_by_symbol(const CompileComponent *component,
                                            const char *number) {
  for (size_t i = 0; i < component->pin_count; ++i)
    if (strcmp(component->pins[i].symbol_pin, number) == 0)
      return &component->pins[i];
  return NULL;
}

static const CompilePin *find_pin_by_pad(const CompileComponent *component,
                                         const char *number) {
  for (size_t i = 0; i < component->pin_count; ++i)
    if (strcmp(component->pins[i].pad, number) == 0)
      return &component->pins[i];
  return NULL;
}

static bool validate_component_assets(CompileComponent *component,
                                      CompileAsset *symbol,
                                      CompileAsset *footprint) {
  if (component->pin_count != symbol->symbol_pin_count ||
      component->pin_count != footprint->footprint_pad_count)
    return false;
  for (size_t i = 0; i < symbol->symbol_pin_count; ++i)
    if (!find_pin_by_symbol(component, symbol->symbol_pins[i].number))
      return false;
  for (size_t i = 0; i < footprint->footprint_pad_count; ++i)
    if (!find_pin_by_pad(component, footprint->footprint_pads[i]))
      return false;
  component->symbol_asset = symbol;
  component->footprint_asset = footprint;
  return true;
}

static bool ir_list_has_head(const IRNode *node, const char *name) {
  const IRNode *head = ir_list_head(node);
  return node && node->kind == IR_NODE_LIST && head &&
         head->kind == IR_NODE_ATOM && head->text &&
         strcmp(head->text, name) == 0;
}

static bool insert_symbol_header_field(IRNode *symbol, IRNode *field) {
  if (!symbol || !field || symbol->kind != IR_NODE_LIST ||
      (!ir_list_has_head(field, "pin_numbers") &&
       !ir_list_has_head(field, "pin_names") &&
       !ir_list_has_head(field, "exclude_from_sim") &&
       !ir_list_has_head(field, "in_bom") &&
       !ir_list_has_head(field, "on_board"))) {
    return false;
  }
  if (field->parent && ir_node_detach(field) != IR_STATUS_OK)
    return false;

  IRNode *anchor = NULL;
  for (IRNode *child = symbol->first_child; child; child = child->next) {
    if (ir_list_has_head(child, "property") ||
        ir_list_has_head(child, "symbol")) {
      anchor = child;
      break;
    }
  }
  return anchor ? ir_list_insert_before(symbol, anchor, field) == IR_STATUS_OK
                : ir_list_append(symbol, field) == IR_STATUS_OK;
}

static bool insert_symbol_property(IRNode *symbol, IRNode *property) {
  if (!symbol || !property || !ir_list_has_head(property, "property"))
    return false;
  if (property->parent && ir_node_detach(property) != IR_STATUS_OK)
    return false;
  for (IRNode *child = symbol->first_child; child; child = child->next) {
    if (ir_list_has_head(child, "symbol"))
      return ir_list_insert_before(symbol, child, property) == IR_STATUS_OK;
  }
  return ir_list_append(symbol, property) == IR_STATUS_OK;
}

static bool ensure_symbol_header_field(Arena *arena, IRNode *symbol,
                                       const char *name, const char *value) {
  IRNode *existing = (IRNode *)ir_list_find(symbol, name);
  if (existing) {
    const IRNode *arg = ir_child_at(existing, 1u);
    if (arg && arg->kind == IR_NODE_ATOM && arg->text &&
        (strcmp(arg->text, "yes") == 0 || strcmp(arg->text, "no") == 0)) {
      return insert_symbol_header_field(symbol, existing);
    }
    if (ir_node_detach(existing) != IR_STATUS_OK)
      return false;
  }
  IRNode *field = make_field_atom(arena, name, value);
  return field && insert_symbol_header_field(symbol, field);
}

static bool ensure_pin_names_field(Arena *arena, IRNode *symbol) {
  IRNode *existing = (IRNode *)ir_list_find(symbol, "pin_names");
  if (existing) {
    const IRNode *offset = ir_child_at(existing, 1u);
    const IRNode *offset_head = ir_list_head(offset);
    const IRNode *offset_value = ir_child_at(offset, 1u);
    if (offset && offset->kind == IR_NODE_LIST && offset_head &&
        offset_head->kind == IR_NODE_ATOM &&
        text_eq(offset_head->text, "offset") && offset_value &&
        (offset_value->kind == IR_NODE_ATOM ||
         offset_value->kind == IR_NODE_STRING)) {
      return insert_symbol_header_field(symbol, existing);
    }
    if (ir_node_detach(existing) != IR_STATUS_OK)
      return false;
  }
  IRNode *field = new_list(arena, "pin_names");
  IRNode *offset = new_list(arena, "offset");
  if (!field || !offset || !append_atom(arena, offset, "1.016") ||
      !append_node(field, offset))
    return false;
  return insert_symbol_header_field(symbol, field);
}

static bool ensure_pin_numbers_field(Arena *arena, IRNode *symbol) {
  IRNode *existing = (IRNode *)ir_list_find(symbol, "pin_numbers");
  if (existing) {
    const IRNode *arg = ir_child_at(existing, 1u);
    if (arg && arg->kind == IR_NODE_ATOM && text_eq(arg->text, "hide")) {
      return insert_symbol_header_field(symbol, existing);
    }
    if (ir_node_detach(existing) != IR_STATUS_OK)
      return false;
  }
  IRNode *field = make_field_atom(arena, "pin_numbers", "hide");
  return field && insert_symbol_header_field(symbol, field);
}

static bool normalize_library_property_hide(Arena *arena, IRNode *property) {
  IRNode *effects = (IRNode *)ir_list_find(property, "effects");
  if (!effects)
    return true;

  for (IRNode *child = effects->first_child; child;) {
    IRNode *next = child->next;
    if (ir_list_has_head(child, "hide")) {
      if (ir_node_detach(child) != IR_STATUS_OK)
        return false;
      if (!append_atom(arena, effects, "hide"))
        return false;
    }
    child = next;
  }
  return true;
}

static bool normalize_library_properties(Arena *arena, IRNode *symbol) {
  for (IRNode *child = symbol->first_child; child; child = child->next) {
    if (ir_list_has_head(child, "property") &&
        !normalize_library_property_hide(arena, child))
      return false;
  }
  return true;
}

static bool normalize_lib_symbol_node(Arena *arena, IRNode *symbol) {
  if (!arena || !symbol || symbol->kind != IR_NODE_LIST ||
      !ir_list_head(symbol) || !ir_child_at(symbol, 1u))
    return false;

  if (!normalize_library_properties(arena, symbol) ||
      !ensure_pin_numbers_field(arena, symbol) ||
      !ensure_pin_names_field(arena, symbol) ||
      !ensure_symbol_header_field(arena, symbol, "exclude_from_sim", "no") ||
      !ensure_symbol_header_field(arena, symbol, "in_bom", "yes") ||
      !ensure_symbol_header_field(arena, symbol, "on_board", "yes"))
    return false;

  if (!ir_list_find_named(symbol, "property", "Datasheet")) {
    IRNode *datasheet =
        make_property(arena, "Datasheet", "~", 0, 0, 0, NULL, NULL, NULL, true);
    if (!datasheet || !insert_symbol_property(symbol, datasheet))
      return false;
  }

  return true;
}

static bool reference_has_prefix(const char *reference, char prefix) {
  return reference && reference[0] == prefix;
}

static size_t schematic_reference_ordinal(const CompileModel *model,
                                          size_t component_index,
                                          char prefix) {
  const char *reference = model->components[component_index].reference;
  size_t ordinal = 0u;
  /* Order by reference text rather than source array order so that harmless
   * JSON component reordering preserves byte-identical schematic output. */
  for (size_t i = 0; i < model->component_count; ++i) {
    const char *other = model->components[i].reference;
    if (i != component_index && reference_has_prefix(other, prefix) &&
        reference && strcmp(other, reference) < 0)
      ++ordinal;
  }
  return ordinal;
}

/* A compact, deterministic first-pass schematic arrangement.  It groups the
 * main ICs centrally, connectors on the right, resistors on the left, and
 * capacitors below the IC region.  It is a presentation heuristic, not an
 * electrical or topology-aware placement optimizer. */
static void schematic_component_origin(const CompileModel *model,
                                       size_t component_index,
                                       int64_t *x_nm, int64_t *y_nm) {
  const CompileComponent *component = &model->components[component_index];
  const char prefix = component->reference && component->reference[0]
                          ? component->reference[0]
                          : '?';
  const size_t ordinal = schematic_reference_ordinal(
      model, component_index, prefix);
  const int64_t mm = INT64_C(1000000);

  if (prefix == 'U') {
    *x_nm = INT64_C(130) * mm + (int64_t)(ordinal % 2u) * INT64_C(55) * mm;
    *y_nm = INT64_C(100) * mm + (int64_t)(ordinal / 2u) * INT64_C(48) * mm;
  } else if (prefix == 'J' || prefix == 'P') {
    *x_nm = INT64_C(220) * mm + (int64_t)(ordinal / 2u) * INT64_C(38) * mm;
    *y_nm = INT64_C(88) * mm + (int64_t)(ordinal % 2u) * INT64_C(72) * mm;
  } else if (prefix == 'R') {
    *x_nm = INT64_C(72) * mm + (int64_t)(ordinal % 3u) * INT64_C(28) * mm;
    *y_nm = INT64_C(96) * mm + (int64_t)(ordinal / 3u) * INT64_C(28) * mm;
  } else if (prefix == 'C') {
    *x_nm = INT64_C(112) * mm + (int64_t)(ordinal % 3u) * INT64_C(30) * mm;
    *y_nm = INT64_C(155) * mm + (int64_t)(ordinal / 3u) * INT64_C(24) * mm;
  } else {
    *x_nm = INT64_C(72) * mm + (int64_t)(component_index % 4u) * INT64_C(45) * mm;
    *y_nm = INT64_C(182) * mm + (int64_t)(component_index / 4u) * INT64_C(18) * mm;
  }
  const int64_t grid=INT64_C(1270000);
  *x_nm=((*x_nm+grid/2)/grid)*grid;
  *y_nm=((*y_nm+grid/2)/grid)*grid;
}

static void schematic_symbol_pin_bounds(const CompileAsset *asset,
                                        int64_t *max_x_nm,
                                        int64_t *max_y_nm) {
  *max_x_nm = 0;
  *max_y_nm = 0;
  for (size_t i = 0; i < asset->symbol_pin_count; ++i) {
    if (asset->symbol_pins[i].x_nm > *max_x_nm)
      *max_x_nm = asset->symbol_pins[i].x_nm;
    if (asset->symbol_pins[i].y_nm > *max_y_nm)
      *max_y_nm = asset->symbol_pins[i].y_nm;
  }
}

static bool make_schematic(Arena *arena, const CompileModel *model,
                           CompileAsset *symbols, size_t symbol_count,
                           const unsigned char seed[32], char **out_text,
                           size_t *out_length) {
  IRNode *root = new_list(arena, "kicad_sch");
  IRNode *lib_symbols = new_list(arena, "lib_symbols");
  char root_uuid[37];
  if (!root || !lib_symbols)
    return false;
  (void)uuid_for(seed, "schematic-root", root_uuid);
  IRNode *version = make_field_atom(arena, "version", "20250114");
  IRNode *generator = make_field_string(arena, "generator", "eeschema");
  IRNode *generator_version =
      make_field_string(arena, "generator_version", "9.0");
  IRNode *uuid = make_field_string(arena, "uuid", root_uuid);
  IRNode *paper = make_field_string(arena, "paper", "A4");
  if (!version || !generator || !generator_version || !uuid || !paper ||
      !append_node(root, version) || !append_node(root, generator) ||
      !append_node(root, generator_version) || !append_node(root, uuid) ||
      !append_node(root, paper))
    return false;

  for (size_t i = 0; i < symbol_count; ++i) {
    IRNode *copy = ir_node_clone(arena, symbols[i].definition, NULL);
    if (!copy)
      return false;
    IRNode *name = (IRNode *)ir_child_at(copy, 1u);
    char qualified[400];
    if (snprintf(qualified, sizeof(qualified), "%s:%s", symbols[i].nickname,
                 symbols[i].entry) < 0 ||
        !set_node_text(arena, name, IR_NODE_STRING, qualified))
      return false;
    if (!normalize_lib_symbol_node(arena, copy))
      return false;
    if (!append_node(lib_symbols, copy))
      return false;
  }
  if (!append_node(root, lib_symbols))
    return false;

  for (size_t ci = 0; ci < model->component_count; ++ci) {
    const CompileComponent *component = &model->components[ci];
    int64_t x0 = 0;
    int64_t y0 = 0;
    int64_t max_pin_x = 0;
    int64_t max_pin_y = 0;
    schematic_component_origin(model, ci, &x0, &y0);
    schematic_symbol_pin_bounds(component->symbol_asset, &max_pin_x,
                                &max_pin_y);
    char label[512];
    char uuid_text[37];
    IRNode *symbol = new_list(arena, "symbol");
    if (!symbol ||
        !append_node(
            symbol, make_field_string(arena, "lib_id", component->symbol_id)) ||
        !append_node(symbol, make_at(arena, x0, y0, 0)) ||
        !append_node(symbol, make_field_atom(arena, "unit", "1")) ||
        !append_node(symbol,
                     make_field_atom(arena, "exclude_from_sim", "no")) ||
        !append_node(symbol, make_field_atom(arena, "in_bom", "yes")) ||
        !append_node(symbol, make_field_atom(arena, "on_board", "yes")) ||
        !append_node(symbol, make_field_atom(arena, "dnp", "no")) ||
        !append_node(symbol,
                     make_field_atom(arena, "fields_autoplaced", "yes")))
      return false;
    (void)snprintf(label, sizeof(label), "symbol:%s", component->reference);
    (void)uuid_for(seed, label, uuid_text);
    if (!append_node(symbol, make_field_string(arena, "uuid", uuid_text)))
      return false;

    const int64_t property_x = x0 + max_pin_x + INT64_C(5080000);
    const int64_t property_y = y0 - max_pin_y - INT64_C(5080000);
    if (!append_node(symbol,
                     make_property(arena, "Reference", component->reference,
                                   property_x, property_y,
                                   0, NULL, NULL, NULL, false)))
      return false;
    if (!append_node(symbol,
                     make_property(arena, "Value", component->value,
                                   property_x, property_y + INT64_C(2540000),
                                   0, NULL, NULL, NULL, false)))
      return false;
    if (!append_node(symbol,
                     make_property(arena, "Footprint", component->footprint_id,
                                   x0, y0 + INT64_C(5080000), 0, NULL, NULL,
                                   NULL, true)))
      return false;
    if (!append_node(symbol, make_property(arena, "Datasheet",
                                           component->datasheet ? component->datasheet : "~",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "Copper Part ID",
                                           component->part_id ? component->part_id : "",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "Manufacturer",
                                           component->manufacturer ? component->manufacturer : "",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "MPN",
                                           component->mpn ? component->mpn : "",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "Copper Identity Status",
                                           component->identity_status ? component->identity_status : "UNVERIFIED",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "Copper Identity Source URL",
                                           component->identity_source_url ? component->identity_source_url : "",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "Copper Identity Source Document",
                                           component->identity_source_document ? component->identity_source_document : "",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "Copper Identity Verified By",
                                           component->identity_verified_by ? component->identity_verified_by : "",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "Copper Identity Verified On",
                                           component->identity_verified_on ? component->identity_verified_on : "",
                                           x0, y0, 0, NULL, NULL, NULL, true)) ||
        !append_node(symbol, make_property(arena, "Copper Simulation Model",
                                           component->simulation_model_id ? component->simulation_model_id : "",
                                           x0, y0, 0, NULL, NULL, NULL, true)))
      return false;
    if (component->lcsc_id && component->lcsc_id[0] &&
        !append_node(symbol, make_property(arena, "LCSC", component->lcsc_id,
                                           x0, y0, 0, NULL, NULL, NULL, true)))
      return false;

    for (size_t pi = 0; pi < component->symbol_asset->symbol_pin_count; ++pi) {
      const SymbolPinInfo *pin_info = &component->symbol_asset->symbol_pins[pi];
      const CompilePin *mapped =
          find_pin_by_symbol(component, pin_info->number);
      if (!mapped)
        return false;
      (void)snprintf(label, sizeof(label), "symbol-pin:%s:%s",
                     component->reference, pin_info->number);
      (void)uuid_for(seed, label, uuid_text);
      IRNode *pin = new_list(arena, "pin");
      if (!pin || !append_string(arena, pin, pin_info->number) ||
          !append_node(pin, make_field_string(arena, "uuid", uuid_text)) ||
          !append_node(symbol, pin))
        return false;
    }
    IRNode *instances = new_list(arena, "instances");
    IRNode *project = new_list(arena, "project");
    IRNode *path = new_list(arena, "path");
    char sheet_path[40];
    (void)snprintf(sheet_path, sizeof(sheet_path), "/%s", root_uuid);
    if (!instances || !project || !path ||
        !append_string(arena, project, model->name) ||
        !append_string(arena, path, sheet_path))
      return false;
    IRNode *reference =
        make_field_string(arena, "reference", component->reference);
    IRNode *unit = make_field_atom(arena, "unit", "1");
    if (!reference || !unit || !append_node(path, reference) ||
        !append_node(path, unit) || !append_node(project, path) ||
        !append_node(instances, project) || !append_node(symbol, instances) ||
        !append_node(root, symbol))
      return false;

    for (size_t pi = 0; pi < component->symbol_asset->symbol_pin_count; ++pi) {
      const SymbolPinInfo *pin_info = &component->symbol_asset->symbol_pins[pi];
      const CompilePin *mapped =
          find_pin_by_symbol(component, pin_info->number);
      if (!mapped)
        return false;
      int64_t px = x0 + pin_info->x_nm;
      int64_t py = y0 - pin_info->y_nm;
      if (!mapped->net) {
        IRNode *nc = new_list(arena, "no_connect");
        if (!nc || !append_node(nc, make_at_xy(arena, px, py)))
          return false;
        (void)snprintf(label, sizeof(label), "no-connect:%s:%s",
                       component->reference, pin_info->number);
        if (!add_uuid_field(arena, nc, seed, label) || !append_node(root, nc))
          return false;
      } else {
        IRNode *node = new_list(arena, "label");
        IRNode *effects = new_list(arena, "effects");
        IRNode *font = new_list(arena, "font");
        IRNode *size = new_list(arena, "size");
        IRNode *justify = new_list(arena, "justify");
        if (!node || !append_string(arena, node, mapped->net) ||
            !append_node(node, make_at(arena, px, py, 0)) ||
            !append_atom(arena, size, "1.0") ||
            !append_atom(arena, size, "1.0") || !append_node(font, size) ||
            !append_node(effects, font) ||
            !append_atom(arena, justify,
                         pin_info->x_nm < 0 ? "right" : "left") ||
            !append_atom(arena, justify, "bottom") ||
            !append_node(effects, justify) || !append_node(node, effects))
          return false;
        (void)snprintf(label, sizeof(label), "label:%s:%s",
                       component->reference, pin_info->number);
        if (!add_uuid_field(arena, node, seed, label) ||
            !append_node(root, node))
          return false;
      }
    }
  }
  for(size_t i=0;i<model->external_power_count;++i) {
    char ref[24],tag[96],sheet_path[40];
    (void)snprintf(ref,sizeof(ref),"#FLG%02u",(unsigned)(i+1));
    (void)snprintf(sheet_path,sizeof(sheet_path),"/%s",root_uuid);
    const SymbolPinInfo *info=&model->power_flag->symbol_pins[0];
    int64_t x=INT64_C(25400000)+(int64_t)i*INT64_C(38100000),y=INT64_C(25400000);
    IRNode *sym=new_list(arena,"symbol"),*pin=new_list(arena,"pin"),*instances=new_list(arena,"instances"),*prj=new_list(arena,"project"),*path=new_list(arena,"path");
    if(!sym||!pin||!instances||!prj||!path||
       !append_node(sym,make_field_string(arena,"lib_id","power:PWR_FLAG"))||
       !append_node(sym,make_at(arena,x,y,0))||!append_node(sym,make_field_atom(arena,"unit","1"))||
       !append_node(sym,make_field_atom(arena,"exclude_from_sim","yes"))||
       !append_node(sym,make_field_atom(arena,"in_bom","no"))||!append_node(sym,make_field_atom(arena,"on_board","no"))||
       !append_node(sym,make_field_atom(arena,"dnp","no"))||
       !append_node(sym,make_property(arena,"Reference",ref,x,y,0,NULL,NULL,NULL,true))||
       !append_node(sym,make_property(arena,"Value","PWR_FLAG",x,y-INT64_C(2540000),0,NULL,NULL,NULL,false))||
       !append_node(sym,make_property(arena,"Footprint","",x,y,0,NULL,NULL,NULL,true))||
       !append_string(arena,pin,info->number)||!append_string(arena,prj,model->name)||
       !append_string(arena,path,sheet_path)||!append_node(path,make_field_string(arena,"reference",ref))||
       !append_node(path,make_field_atom(arena,"unit","1"))||!append_node(prj,path)||!append_node(instances,prj)||!append_node(sym,instances))return false;
    (void)snprintf(tag,sizeof(tag),"power-flag:%s",ref);if(!add_uuid_field(arena,sym,seed,tag))return false;
    (void)snprintf(tag,sizeof(tag),"power-pin:%s",ref);if(!add_uuid_field(arena,pin,seed,tag)||!append_node(sym,pin)||!append_node(root,sym))return false;
    IRNode *label=new_list(arena,"label"),*effects=ir_parse(arena,"(effects (font (size 1 1)) (justify left bottom))",strlen("(effects (font (size 1 1)) (justify left bottom))"),NULL);
    if(!label||!effects||!append_string(arena,label,model->external_power_nets[i])||!append_node(label,make_at(arena,x+info->x_nm,y-info->y_nm,0))||!append_node(label,effects))return false;
    (void)snprintf(tag,sizeof(tag),"power-label:%s",ref);if(!add_uuid_field(arena,label,seed,tag)||!append_node(root,label))return false;
  }
  IRNode *sheet_instances = new_list(arena, "sheet_instances");
  IRNode *path = make_field_string(arena, "path", "/");
  IRNode *page = make_field_string(arena, "page", "1");
  if (!sheet_instances || !path || !page || !append_node(path, page) ||
      !append_node(sheet_instances, path) ||
      !append_node(root, sheet_instances) ||
      !append_node(root, make_field_atom(arena, "embedded_fonts", "no")))
    return false;
  IRWriteOptions write_options = ir_write_options_default();
  write_options.pretty = true;
  write_options.final_newline = true;
  return ir_to_string(root, &write_options, out_text, out_length, NULL) ==
         IR_STATUS_OK;
}

static bool append_layer(Arena *arena, IRNode *layers, const char *ordinal,
                         const char *name, const char *type) {
  IRNode *layer = ir_node_list(arena);
  return layer && append_atom(arena, layer, ordinal) &&
         append_string(arena, layer, name) && append_atom(arena, layer, type) &&
         append_node(layers, layer);
}

static bool strip_library_footprint_fields(IRNode *footprint) {
  IRNode *child = footprint ? footprint->first_child : NULL;
  while (child) {
    IRNode *next = child->next;
    const IRNode *head = ir_child_at(child, 0);
    if (head && head->text &&
        (strcmp(head->text, "version") == 0 ||
         strcmp(head->text, "generator") == 0 ||
         strcmp(head->text, "at") == 0 || strcmp(head->text, "uuid") == 0 ||
         strcmp(head->text, "tstamp") == 0 ||
         strcmp(head->text, "property") == 0 ||
         strcmp(head->text, "path") == 0 ||
         strcmp(head->text, "sheetname") == 0 ||
         strcmp(head->text, "sheetfile") == 0 ||
         strcmp(head->text, "attr") == 0)) {
      if (ir_node_detach(child) != IR_STATUS_OK)
        return false;
    }
    child = next;
  }
  return true;
}

static bool rekey_footprint_children(Arena *arena, IRNode *fp,
                                     const unsigned char seed[32],
                                     const char *ref) {
  size_t ordinal = 0;
  for (IRNode *record = fp->first_child; record;
       record = record->next, ++ordinal) {
    const IRNode *head = ir_child_at(record, 0);
    if (!head || !head->text)
      continue;
    bool had_id = false;
    for (IRNode *field = record->first_child; field;) {
      IRNode *next = field->next;
      const IRNode *h = ir_child_at(field, 0);
      if (h && (text_eq(h->text, "uuid") || text_eq(h->text, "tstamp"))) {
        if (ir_node_detach(field) != IR_STATUS_OK)
          return false;
        had_id = true;
      }
      field = next;
    }
    if (text_eq(head->text, "pad"))
      continue;
    bool graphic =
        text_eq(head->text, "fp_line") || text_eq(head->text, "fp_arc") ||
        text_eq(head->text, "fp_circle") || text_eq(head->text, "fp_rect") ||
        text_eq(head->text, "fp_poly") || text_eq(head->text, "fp_text") ||
        text_eq(head->text, "fp_text_box") || text_eq(head->text, "fp_curve");
    if (had_id || graphic) {
      char label[256];
      int n = snprintf(label, sizeof(label), "footprint-child:%s:%zu", ref,
                       ordinal);
      if (n < 0 || (size_t)n >= sizeof(label) ||
          !add_uuid_field(arena, record, seed, label))
        return false;
    }
  }
  return true;
}

static bool make_board(Arena *arena, const CompileModel *model,
                       const unsigned char seed[32],
                       const char *schematic_filename, char **out_text,
                       size_t *out_length) {
  IRNode *root = new_list(arena, "kicad_pcb");
  IRNode *layers = new_list(arena, "layers");
  if (!root || !layers)
    return false;
  if (!append_node(root, make_field_atom(arena, "version", "20241229")) ||
      !append_node(root, make_field_string(arena, "generator", "pcbnew")) ||
      !append_node(root, make_field_string(arena, "generator_version", "9.0")))
    return false;
  IRNode *general = new_list(arena, "general");
  char thickness_text[64];
  (void)snprintf(thickness_text, sizeof(thickness_text), "%" PRId64 ".%06" PRId64,
                 model->board_thickness_nm / INT64_C(1000000),
                 model->board_thickness_nm % INT64_C(1000000));
  IRNode *thickness = make_field_atom(arena, "thickness", thickness_text);
  if (!general || !thickness || !append_node(general, thickness) ||
      !append_node(root, general) ||
      !append_node(root, make_field_string(arena, "paper", "A4")))
    return false;
  if (!append_layer(arena, layers, "0", "F.Cu", "signal") ||
      !append_layer(arena, layers, "2", "B.Cu", "signal") ||
      !append_layer(arena, layers, "3", "B.Adhes", "user") ||
      !append_layer(arena, layers, "5", "F.SilkS", "user") ||
      !append_layer(arena, layers, "7", "B.SilkS", "user") ||
      !append_layer(arena, layers, "9", "F.Mask", "user") ||
      !append_layer(arena, layers, "11", "B.Mask", "user") ||
      !append_layer(arena, layers, "13", "Dwgs.User", "user") ||
      !append_layer(arena, layers, "25", "Edge.Cuts", "user") ||
      !append_layer(arena, layers, "31", "F.CrtYd", "user") ||
      !append_layer(arena, layers, "33", "B.CrtYd", "user") ||
      !append_layer(arena, layers, "35", "F.Fab", "user") ||
      !append_layer(arena, layers, "37", "B.Fab", "user") ||
      !append_layer(arena, layers, "1", "F.Adhes", "user") ||
      !append_layer(arena, layers, "19", "F.Paste", "user") ||
      !append_layer(arena, layers, "21", "B.Paste", "user") ||
      !append_node(root, layers))
    return false;
  IRNode *setup = new_list(arena, "setup");
  IRNode *mask = new_list(arena, "pad_to_mask_clearance");
  if (!setup || !mask || !append_atom(arena, mask, "0.05") ||
      !append_node(setup, mask) || !append_node(root, setup))
    return false;
  IRNode *net0 = ir_node_list(arena);
  if (!net0 || !append_atom(arena, net0, "net") ||
      !append_atom(arena, net0, "0") || !append_string(arena, net0, "") ||
      !append_node(root, net0))
    return false;
  for (size_t i = 0; i < model->net_count; ++i) {
    IRNode *net = ir_node_list(arena);
    const char *qualified_name =
        root_sheet_net_name(arena, model->nets[i].name);
    if (!net || !append_atom(arena, net, "net") ||
        !append_node(net, ir_node_atom_u64(arena, model->nets[i].id)) ||
        !qualified_name || !append_string(arena, net, qualified_name) ||
        !append_node(root, net))
      return false;
  }
  int64_t cols =
      (model->board_width_nm - INT64_C(10000000)) / INT64_C(12500000);
  if (cols < 1)
    cols = 1;
  for (size_t ci = 0; ci < model->component_count; ++ci) {
    const CompileComponent *component = &model->components[ci];
    int64_t x = component->board_x_nm;
    int64_t y = component->board_y_nm;
    if (x == 0 && y == 0) {
      x = INT64_C(7500000) + (int64_t)(ci % (size_t)cols) * INT64_C(12500000);
      y = INT64_C(7500000) + (int64_t)(ci / (size_t)cols) * INT64_C(12500000);
    }
    if (x < INT64_C(2500000) || x > model->board_width_nm - INT64_C(2500000) ||
        y < INT64_C(2500000) || y > model->board_height_nm - INT64_C(2500000))
      return false;
    IRNode *fp =
        ir_node_clone(arena, component->footprint_asset->definition, NULL);
    if (!fp || !strip_library_footprint_fields(fp) ||
        !rekey_footprint_children(arena, fp, seed, component->reference))
      return false;
    IRNode *name = (IRNode *)ir_child_at(fp, 1u);
    char uuid[37], field_label[256];
    if (!set_node_text(arena, name, IR_NODE_STRING, component->footprint_id) ||
        !append_node(fp, make_at(arena, x, y, component->board_rotation_mdeg)))
      return false;
    (void)snprintf(field_label, sizeof(field_label), "footprint:%s",
                   component->reference);
    (void)uuid_for(seed, field_label, uuid);
    if (!append_node(fp, make_field_string(arena, "uuid", uuid)))
      return false;

    char property_label[320];
    (void)snprintf(property_label, sizeof(property_label),
                   "pcb-property:%s:Reference", component->reference);
    if (!append_node(fp, make_property(arena, "Reference", component->reference,
                                       x, y - INT64_C(2000000), 0, "F.SilkS",
                                       seed, property_label, false)))
      return false;
    (void)snprintf(property_label, sizeof(property_label),
                   "pcb-property:%s:Value", component->reference);
    if (!append_node(fp, make_property(arena, "Value", component->value, x,
                                       y + INT64_C(2000000), 0, "F.Fab", seed,
                                       property_label, false)))
      return false;
    if (!append_node(fp, make_property(arena, "Copper Part ID",
                                       component->part_id ? component->part_id : "",
                                       x, y, 0, "F.Fab", NULL, NULL, true)) ||
        !append_node(fp, make_property(arena, "Manufacturer",
                                       component->manufacturer ? component->manufacturer : "",
                                       x, y, 0, "F.Fab", NULL, NULL, true)) ||
        !append_node(fp, make_property(arena, "MPN",
                                       component->mpn ? component->mpn : "",
                                       x, y, 0, "F.Fab", NULL, NULL, true)) ||
        !append_node(fp, make_property(arena, "Copper Identity Status",
                                       component->identity_status ? component->identity_status : "UNVERIFIED",
                                       x, y, 0, "F.Fab", NULL, NULL, true)) ||
        !append_node(fp, make_property(arena, "Copper Identity Source URL",
                                       component->identity_source_url ? component->identity_source_url : "",
                                       x, y, 0, "F.Fab", NULL, NULL, true)) ||
        !append_node(fp, make_property(arena, "Copper Identity Source Document",
                                       component->identity_source_document ? component->identity_source_document : "",
                                       x, y, 0, "F.Fab", NULL, NULL, true)) ||
        !append_node(fp, make_property(arena, "Copper Identity Verified By",
                                       component->identity_verified_by ? component->identity_verified_by : "",
                                       x, y, 0, "F.Fab", NULL, NULL, true)) ||
        !append_node(fp, make_property(arena, "Copper Identity Verified On",
                                       component->identity_verified_on ? component->identity_verified_on : "",
                                       x, y, 0, "F.Fab", NULL, NULL, true)) ||
        !append_node(fp, make_property(arena, "Copper Simulation Model",
                                       component->simulation_model_id ? component->simulation_model_id : "",
                                       x, y, 0, "F.Fab", NULL, NULL, true)))
      return false;
    if (component->lcsc_id && component->lcsc_id[0] &&
        !append_node(fp, make_property(arena, "LCSC", component->lcsc_id,
                                       x, y, 0, "F.Fab", NULL, NULL, true)))
      return false;

    IRNode *path = make_field_string(arena, "path", "");
    IRNode *sheetname = make_field_string(arena, "sheetname", "/");
    IRNode *sheetfile =
        make_field_string(arena, "sheetfile", schematic_filename);
    if (!path || !sheetname || !sheetfile)
      return false;
    char symbol_uuid_label[256], symbol_uuid[37], path_text[40];
    (void)snprintf(symbol_uuid_label, sizeof(symbol_uuid_label), "symbol:%s",
                   component->reference);
    (void)uuid_for(seed, symbol_uuid_label, symbol_uuid);
    (void)snprintf(path_text, sizeof(path_text), "/%s", symbol_uuid);
    if (!set_node_text(arena, (IRNode *)ir_child_at(path, 1u), IR_NODE_STRING,
                       path_text) ||
        !append_node(fp, path) || !append_node(fp, sheetname) ||
        !append_node(fp, sheetfile))
      return false;
    const IRNode *first_pad = NULL;
    for (const IRNode *n = fp->first_child; n; n = n->next) {
      const IRNode *h = ir_child_at(n, 0);
      if (h && text_eq(h->text, "pad")) {
        first_pad = n;
        break;
      }
    }
    const char *pad_type = first_pad ? (ir_child_at(first_pad, 2u)
                                            ? ir_child_at(first_pad, 2u)->text
                                            : "smd")
                                     : "smd";
    IRNode *attr = new_list(arena, "attr");
    if (!attr ||
        !append_atom(arena, attr,
                     text_eq(pad_type, "smd") ? "smd" : "through_hole") ||
        !append_node(fp, attr))
      return false;
    for (IRNode *pad = fp->first_child; pad; pad = pad->next) {
      const IRNode *h = ir_child_at(pad, 0);
      if (!h || !text_eq(h->text, "pad"))
        continue;
      const IRNode *pad_name = ir_child_at(pad, 1u);
      if (!pad_name || !pad_name->text)
        return false;
      const CompilePin *mapping = find_pin_by_pad(component, pad_name->text);
      if (!mapping)
        return false;
      const CompileNet *net_info = find_net(model, mapping->net);
      uint32_t net_id = net_info ? net_info->id : 0u;
      const char *qualified_name = "";
      if (mapping->net) {
        qualified_name = root_sheet_net_name(arena, mapping->net);
        if (!qualified_name)
          return false;
      }
      IRNode *net = new_list(arena, "net");
      if (!net || !append_node(net, ir_node_atom_u64(arena, net_id)) ||
          !append_string(arena, net, qualified_name) || !append_node(pad, net))
        return false;
      char pad_uuid_label[256];
      (void)snprintf(pad_uuid_label, sizeof(pad_uuid_label), "pad:%s:%s",
                     component->reference, pad_name->text);
      if (!add_uuid_field(arena, pad, seed, pad_uuid_label))
        return false;
    }
    if (!append_node(root, fp))
      return false;
  }
  IRNode *outline = new_list(arena, "gr_rect");
  IRNode *start = new_list(arena, "start");
  IRNode *end = new_list(arena, "end");
  IRNode *stroke = new_list(arena, "stroke");
  IRNode *stroke_width = make_field_atom(arena, "width", "0.05");
  IRNode *stroke_type = make_field_atom(arena, "type", "default");
  if (!outline || !start || !end || !stroke || !stroke_width || !stroke_type ||
      !append_atom(arena, start, "0") || !append_atom(arena, start, "0") ||
      !append_node(end, ir_node_atom_nm(arena, model->board_width_nm)) ||
      !append_node(end, ir_node_atom_nm(arena, model->board_height_nm)) ||
      !append_node(stroke, stroke_width) || !append_node(stroke, stroke_type) ||
      !append_node(outline, start) || !append_node(outline, end) ||
      !append_node(outline, stroke) ||
      !append_node(outline, make_field_atom(arena, "fill", "none")) ||
      !append_node(outline, make_field_string(arena, "layer", "Edge.Cuts")) ||
      !add_uuid_field(arena, outline, seed, "board-outline") ||
      !append_node(root, outline) ||
      !append_node(root, make_field_atom(arena, "embedded_fonts", "no")))
    return false;

  IRWriteOptions write_options = ir_write_options_default();
  write_options.pretty = true;
  write_options.final_newline = true;
  return ir_to_string(root, &write_options, out_text, out_length, NULL) ==
         IR_STATUS_OK;
}

static bool write_atomic(const char *path, const char *data, size_t length) {
  FsStatus status = fs_write_file_atomic_exclusive(path, data, length);
  if (status != FS_OK)
    fprintf(stderr,
            "[KiCad compiler] atomic output failed: status=%s path='%s' bytes=%zu\n",
            fs_status_name(status), path ? path : "(null)", length);
  return status == FS_OK;
}

/* Project-local asset snapshot: one file per used symbol library and one
 * selected footprint per used footprint ID. Do not rely on global tables. */
static bool write_local_libraries(Arena *a, const char *project,
                                  const char *source,
                                  const CompileAsset *assets, size_t count,
                                  bool symbols) {
  char dest[COMPILER_PATH_CAP], src[COMPILER_PATH_CAP];
  char sub[COMPILER_PATH_CAP], source_dir[COMPILER_PATH_CAP];
  char name[400], uri[800], table_path[COMPILER_PATH_CAP];
  const char *kind = symbols ? "symbols" : "footprints";
  char relative[80];
  (void)snprintf(relative, sizeof(relative), ".copper/assets/%s", kind);

  FsStatus fs_status = fs_path_join(dest, sizeof(dest), project, relative);
  if (fs_status != FS_OK) {
    fprintf(stderr, "[KiCad compiler] asset destination path join failed: %s\n",
            fs_status_name(fs_status));
    return false;
  }
  fs_status = fs_create_directories(dest);
  if (fs_status != FS_OK) {
    fprintf(stderr,
            "[KiCad compiler] asset destination directory creation failed: status=%s path='%s'\n",
            fs_status_name(fs_status), dest);
    return false;
  }

  IRNode *table = new_list(a, symbols ? "sym_lib_table" : "fp_lib_table");
  if (!table || !append_node(table, make_field_atom(a, "version", "7"))) {
    fprintf(stderr, "[KiCad compiler] asset library table allocation failed (%s).\n",
            kind);
    return false;
  }

  for (size_t i = 0u; i < count; ++i) {
    const CompileAsset *asset = &assets[i];
    bool first = true;
    for (size_t j = 0u; j < i; ++j)
      if (text_eq(asset->nickname, assets[j].nickname)) first = false;

    (void)snprintf(name, sizeof(name), "%s.%s", asset->nickname,
                   symbols ? "kicad_sym" : "pretty");
    fs_status = fs_path_join(sub, sizeof(sub), dest, name);
    if (fs_status != FS_OK) {
      fprintf(stderr,
              "[KiCad compiler] local asset library path join failed: status=%s library='%s'\n",
              fs_status_name(fs_status), name);
      return false;
    }
    fs_status = fs_path_join(source_dir, sizeof(source_dir), source, name);
    if (fs_status != FS_OK) {
      fprintf(stderr,
              "[KiCad compiler] source asset library path join failed: status=%s library='%s' root='%s'\n",
              fs_status_name(fs_status), name, source);
      return false;
    }

    if (first) {
      IRNode *entry = new_list(a, "lib");
      (void)snprintf(uri, sizeof(uri), "${KIPRJMOD}/%s/%s", relative, name);
      if (!entry ||
          !append_node(entry, make_field_string(a, "name", asset->nickname)) ||
          !append_node(entry, make_field_string(a, "type", "KiCad")) ||
          !append_node(entry, make_field_string(a, "uri", uri)) ||
          !append_node(entry, make_field_string(a, "options", "")) ||
          !append_node(entry, make_field_string(
                              a, "descr", "Copper project asset snapshot")) ||
          !append_node(table, entry)) {
        fprintf(stderr,
                "[KiCad compiler] local library table entry allocation failed: %s\n",
                asset->nickname);
        return false;
      }
    }

    if (symbols) {
      if (first) {
        fs_status = fs_copy_file_exclusive(source_dir, sub);
        if (fs_status != FS_OK) {
          fprintf(stderr,
                  "[KiCad compiler] symbol library copy failed: status=%s source='%s' destination='%s'\n",
                  fs_status_name(fs_status), source_dir, sub);
          return false;
        }
      }
    } else {
      fs_status = fs_create_directories(sub);
      if (fs_status != FS_OK) {
        fprintf(stderr,
                "[KiCad compiler] footprint library directory creation failed: status=%s path='%s'\n",
                fs_status_name(fs_status), sub);
        return false;
      }
      (void)snprintf(name, sizeof(name), "%s.kicad_mod", asset->entry);
      fs_status = fs_path_join(src, sizeof(src), source_dir, name);
      if (fs_status != FS_OK) {
        fprintf(stderr,
                "[KiCad compiler] footprint source path join failed: status=%s library='%s' entry='%s'\n",
                fs_status_name(fs_status), source_dir, name);
        return false;
      }
      fs_status = fs_path_join(table_path, sizeof(table_path), sub, name);
      if (fs_status != FS_OK) {
        fprintf(stderr,
                "[KiCad compiler] footprint destination path join failed: status=%s library='%s' entry='%s'\n",
                fs_status_name(fs_status), sub, name);
        return false;
      }
      fs_status = fs_copy_file_exclusive(src, table_path);
      if (fs_status != FS_OK) {
        fprintf(stderr,
                "[KiCad compiler] footprint file copy failed: status=%s source='%s' destination='%s'\n",
                fs_status_name(fs_status), src, table_path);
        return false;
      }
    }
  }

  char *text = NULL;
  size_t length = 0u;
  IRWriteOptions opt = ir_write_options_default();
  opt.pretty = true;
  opt.final_newline = true;
  fs_status = fs_path_join(table_path, sizeof(table_path), project,
                           symbols ? "sym-lib-table" : "fp-lib-table");
  if (fs_status != FS_OK) {
    fprintf(stderr,
            "[KiCad compiler] local library table output path failed: status=%s\n",
            fs_status_name(fs_status));
    return false;
  }
  IRStatus ir_status = ir_to_string(table, &opt, &text, &length, NULL);
  if (ir_status != IR_STATUS_OK) {
    fprintf(stderr,
            "[KiCad compiler] local library table serialization failed: kind=%s status=%d\n",
            kind, (int)ir_status);
    return false;
  }
  bool ok = write_atomic(table_path, text, length);
  ir_string_free(text);
  return ok;
}

static bool verify_model_readback(const CompileModel *m, const SchematicIR *sch,
                                  const Board *pcb) {
  if (sch->symbol_count != m->component_count + m->external_power_count ||
      pcb->footprint_count != m->component_count ||
      pcb->net_count != m->net_count + 1u || pcb->track_count ||
      pcb->arc_track_count || pcb->via_count || pcb->zone_count ||
      pcb->rules.copper_layers != m->layers ||
      sch->no_connect_count != m->no_connect_count || pcb->edge_count != 1u)
    return false;
  const BoardEdge *edge = &pcb->edges[0];
  if (edge->kind != BOARD_EDGE_RECT || edge->p0.x || edge->p0.y ||
      edge->p1.x != m->board_width_nm || edge->p1.y != m->board_height_nm)
    return false;
  size_t pads = 0, labels = 0;
  for (size_t i = 0; i < m->component_count; ++i) {
    const CompileComponent *c = &m->components[i];
    const SchematicSymbol *sym = &sch->symbols[i];
    const BoardFootprint *fp = &pcb->footprints[i];
    if (!text_eq(sym->reference, c->reference) ||
        !text_eq(fp->reference, c->reference) ||
        !text_eq(sym->value, c->value) || !text_eq(fp->value, c->value) ||
        !text_eq(sym->lib_id, c->symbol_id) ||
        !text_eq(sym->footprint, c->footprint_id) ||
        !text_eq(fp->lib_id, c->footprint_id) ||
        fp->pad_count != c->pin_count || sym->pin_count != c->pin_count ||
        !fp->path || !sym->uuid || fp->path[0] != '/' ||
        strcmp(fp->path + 1, sym->uuid) != 0)
      return false;
    pads += c->pin_count;
    for (size_t j = 0; j < c->pin_count; ++j) {
      const CompilePin *pin = &c->pins[j];
      const BoardPad *matched = NULL;
      for (size_t k = 0; k < fp->pad_count; ++k) {
        const BoardPad *pad = &pcb->pads[fp->first_pad + k];
        if (text_eq(pad->number, pin->pad)) {
          matched = pad;
          break;
        }
      }
      const CompileNet *net = find_net(m, pin->net);
      if (!matched || matched->net != (net ? net->id : 0u))
        return false;
      if (net) {
        const BoardNet *actual = board_net_by_id(pcb, matched->net);
        if (!actual || !actual->name || actual->name[0] != '/' ||
            !text_eq(actual->name + 1, pin->net))
          return false;
      }
      const SymbolPinInfo *info = NULL;
      for (size_t k = 0; k < c->symbol_asset->symbol_pin_count; ++k)
        if (text_eq(c->symbol_asset->symbol_pins[k].number, pin->symbol_pin)) {
          info = &c->symbol_asset->symbol_pins[k];
          break;
        }
      if (!info)
        return false;
      bool pin_found = false;
      for (size_t k = 0; k < sym->pin_count; ++k)
        if (text_eq(sch->symbol_pins[sym->first_pin + k].number,
                    pin->symbol_pin))
          pin_found = true;
      if (!pin_found)
        return false;
      int64_t x = sym->position.x + info->x_nm,
              y = sym->position.y - info->y_nm;
      size_t matches = 0;
      if (net) {
        ++labels;
        for (size_t k = 0; k < sch->label_count; ++k)
          if (sch->labels[k].position.x == x &&
              sch->labels[k].position.y == y &&
              text_eq(sch->labels[k].text, pin->net))
            ++matches;
      } else {
        for (size_t k = 0; k < sch->no_connect_count; ++k)
          if (sch->no_connects[k].position.x == x &&
              sch->no_connects[k].position.y == y)
            ++matches;
      }
      if (matches != 1u)
        return false;
    }
  }
  for(size_t i=0;i<m->external_power_count;++i) {
    const SchematicSymbol *f=&sch->symbols[m->component_count+i];
    const SymbolPinInfo *pin=&m->power_flag->symbol_pins[0];size_t matches=0;
    if(f->on_board||f->in_bom||!text_eq(f->lib_id,"power:PWR_FLAG")||f->pin_count!=1u) return false;
    for(size_t k=0;k<sch->label_count;++k) if(text_eq(sch->labels[k].text,m->external_power_nets[i])&&sch->labels[k].position.x==f->position.x+pin->x_nm&&sch->labels[k].position.y==f->position.y-pin->y_nm) ++matches;
    if(matches!=1u)return false;
  }
  return pads == pcb->pad_count && labels + m->external_power_count == sch->label_count;
}

static bool verify_generated_roundtrip(const CompileModel *model,
                                       const char *schematic_path,
                                       const char *board_path, const char *sch,
                                       size_t sch_n, const char *pcb,
                                       size_t pcb_n) {
  Arena arena;
  arena_init(&arena, 65536u);
  SchematicIR schematic;
  SchematicDiag sd;
  Board board;
  BoardDiag bd;
  IRNode *expected_sch = ir_parse(&arena, sch, sch_n, NULL);
  IRNode *expected_pcb = ir_parse(&arena, pcb, pcb_n, NULL);
  unsigned char a[32], b[32];
  bool ok = expected_sch && expected_pcb &&
            schematic_load_kicad(schematic_path, &arena, &schematic, &sd) ==
                SCHEMATIC_OK &&
            board_load_kicad(board_path, &arena, &board, &bd) == BOARD_OK &&
            canonical_ir_digest(expected_sch, a) &&
            canonical_ir_digest(schematic.source_root, b) &&
            memcmp(a, b, sizeof(a)) == 0 &&
            canonical_ir_digest(expected_pcb, a) &&
            canonical_ir_digest(board.source_root, b) &&
            memcmp(a, b, sizeof(a)) == 0 &&
            verify_model_readback(model, &schematic, &board);
  for (size_t ci = 0u; ok && ci < model->component_count; ++ci) {
    const CompileComponent *component = &model->components[ci];
    if (component->part_id &&
        (strstr(sch, component->part_id) == NULL ||
         strstr(pcb, component->part_id) == NULL)) {
      fprintf(stderr, "identity part id not preserved: %s\n", component->reference);
      ok = false;
    }
    if (component->lcsc_id && component->lcsc_id[0] &&
        (strstr(sch, component->lcsc_id) == NULL ||
         strstr(pcb, component->lcsc_id) == NULL)) {
      fprintf(stderr, "LCSC part id not preserved: %s\n", component->reference);
      ok = false;
    }
    if (component->simulation_model_id && component->simulation_model_id[0] &&
        (strstr(sch, component->simulation_model_id) == NULL ||
         strstr(pcb, component->simulation_model_id) == NULL)) {
      fprintf(stderr, "simulation model id not preserved: %s\n", component->reference);
      ok = false;
    }
  }
  arena_destroy(&arena);
  return ok;
}

static bool identity_hash_text(const char *text, char out_hex[65]) {
  unsigned char digest[32];

  if (!text || !out_hex)
    return false;

  fs_sha256_bytes(text, strlen(text), digest);
  fs_sha256_hex(digest, out_hex);

  return true;
}

static bool make_manifest_identity_hashes(
    const char *semantic_design_hex, const char *intent_hex,
    const char *compiler, const char *compiler_version,
    const char *schematic_hex, const char *pcb_hex, const char *project_hex,
    const char *intent_copy_hex, const char *native_roundtrip,
    const char *kicad_oracle, bool manufacturing_ready,
    const char *routing_status, char revision_hex[65],
    char artifact_set_hex[65], char evidence_hex[65]) {
  char revision_material[768];
  char artifact_material[512];
  char evidence_material[512];

  if (!semantic_design_hex || !intent_hex || !compiler || !compiler_version ||
      !schematic_hex || !pcb_hex || !project_hex || !intent_copy_hex ||
      !native_roundtrip || !kicad_oracle || !routing_status || !revision_hex ||
      !artifact_set_hex || !evidence_hex) {
    return false;
  }

  int n = snprintf(revision_material, sizeof(revision_material),
                   "compiler=%s\n"
                   "compiler_version=%s\n"
                   "semantic_design_sha256=%s\n"
                   "intent_sha256=%s\n",
                   compiler, compiler_version, semantic_design_hex, intent_hex);

  if (n < 0 || (size_t)n >= sizeof(revision_material))
    return false;

  n = snprintf(artifact_material, sizeof(artifact_material),
               "schematic=%s\n"
               "pcb=%s\n"
               "project=%s\n"
               ".copper/intent.json=%s\n",
               schematic_hex, pcb_hex, project_hex, intent_copy_hex);

  if (n < 0 || (size_t)n >= sizeof(artifact_material))
    return false;

  n = snprintf(evidence_material, sizeof(evidence_material),
               "native_roundtrip=%s\n"
               "kicad_oracle=%s\n"
               "manufacturing_ready=%s\n"
               "routing_status=%s\n",
               native_roundtrip, kicad_oracle,
               manufacturing_ready ? "true" : "false", routing_status);

  if (n < 0 || (size_t)n >= sizeof(evidence_material))
    return false;

  return identity_hash_text(revision_material, revision_hex) &&
         identity_hash_text(artifact_material, artifact_set_hex) &&
         identity_hash_text(evidence_material, evidence_hex);
}

static bool write_manifest(const CompileModel *model,
                           const unsigned char digest[32],
                           const unsigned char intent_digest[32],
                           const char *project_dir, const char *schematic_path,
                           const char *board_path, const char *project_file,
                           const char *intent_copy) {
  TextBuffer b = {0};

  char hex[65], intent_hex[65], sch_hex[65], pcb_hex[65], pro_hex[65],
      copy_hex[65], revision_hex[65], artifact_set_hex[65], evidence_hex[65];

  fs_sha256_hex(digest, hex);
  fs_sha256_hex(intent_digest, intent_hex);
  FsStatus hash_status = fs_sha256_file_hex(schematic_path, sch_hex);
  if (hash_status != FS_OK) {
    fprintf(stderr, "[KiCad compiler] manifest could not hash schematic: status=%s path='%s'\n",
            fs_status_name(hash_status), schematic_path);
    return false;
  }
  hash_status = fs_sha256_file_hex(board_path, pcb_hex);
  if (hash_status != FS_OK) {
    fprintf(stderr, "[KiCad compiler] manifest could not hash PCB: status=%s path='%s'\n",
            fs_status_name(hash_status), board_path);
    return false;
  }
  hash_status = fs_sha256_file_hex(project_file, pro_hex);
  if (hash_status != FS_OK) {
    fprintf(stderr, "[KiCad compiler] manifest could not hash project: status=%s path='%s'\n",
            fs_status_name(hash_status), project_file);
    return false;
  }
  hash_status = fs_sha256_file_hex(intent_copy, copy_hex);
  if (hash_status != FS_OK) {
    fprintf(stderr, "[KiCad compiler] manifest could not hash copied intent: status=%s path='%s'\n",
            fs_status_name(hash_status), intent_copy);
    return false;
  }
  if (strcmp(copy_hex, intent_hex) != 0) {
    fprintf(stderr, "[KiCad compiler] copied intent hash does not match source hash.\n");
    return false;
  }

  if (!make_manifest_identity_hashes(
          hex, intent_hex, "copper-kicad-design-compiler-c", "1.1.0", sch_hex,
          pcb_hex, pro_hex, copy_hex, "PASS", "UNVERIFIED", false, "NOT_ROUTED",
          revision_hex, artifact_set_hex, evidence_hex)) {
    return false;
  }

  text_buffer_add(&b, "{\n  \"schema\": \"copper.design-compile-manifest\",\n  "
                      "\"schema_version\": 3,\n  \"project\": ");
  text_buffer_json(&b, model->name);
  text_buffer_add(&b, ",\n  \"design_sha256\": ");
  text_buffer_json(&b, hex);
  text_buffer_add(&b, ",\n  \"intent_sha256\": ");
  text_buffer_json(&b, intent_hex);
  text_buffer_add(&b, ",\n  \"identity\": {\n    \"semantic_design_sha256\": ");
  text_buffer_json(&b, hex);
  text_buffer_add(&b, ",\n    \"revision_sha256\": ");
  text_buffer_json(&b, revision_hex);
  text_buffer_add(&b, ",\n    \"artifact_set_sha256\": ");
  text_buffer_json(&b, artifact_set_hex);
  text_buffer_add(&b, ",\n    \"evidence_sha256\": ");
  text_buffer_json(&b, evidence_hex);
  text_buffer_add(
      &b,
      "\n  },\n  \"compiler\": \"copper-kicad-design-compiler-c\",\n  "
      "\"compiler_version\": \"1.1.0\",\n  \"copper_version\": \"2.0.0\",\n  "
      "\"asset_validation\": "
      "\"native_c_parse_and_pin_pad_mapping_passed\",\n  "
      "\"native_roundtrip\": \"PASS\",\n  \"kicad_oracle\": "
      "\"UNVERIFIED\",\n  "
      "\"kicad_version\": null,\n  \"rules_sha256\": null,\n  "
      "\"catalogue_sha256\": null,\n  \"library_versions\": null,\n  "
      "\"manufacturing_ready\": false,\n  \"file_sha256\": {\n    "
      "\"schematic\": ");
  text_buffer_json(&b, sch_hex);
  text_buffer_add(&b, ",\n    \"pcb\": ");
  text_buffer_json(&b, pcb_hex);
  text_buffer_add(&b, ",\n    \"project\": ");
  text_buffer_json(&b, pro_hex);
  text_buffer_add(&b, ",\n    \".copper/intent.json\": ");
  text_buffer_json(&b, copy_hex);
  text_buffer_add(&b, "\n  },\n  \"components\": [\n");
  for (size_t i = 0; i < model->component_count; ++i) {
    const CompileComponent *c = &model->components[i];
    if (i)
      text_buffer_add(&b, ",\n");
    text_buffer_add(&b, "    {\"reference\": ");
    text_buffer_json(&b, c->reference);
    text_buffer_add(&b, ", \"symbol_id\": ");
    text_buffer_json(&b, c->symbol_id);
    text_buffer_add(&b, ", \"footprint_id\": ");
    text_buffer_json(&b, c->footprint_id);
    unsigned char asset[32];
    char asset_hex[65];
    if (!canonical_ir_digest(c->symbol_asset->definition, asset)) {
      fprintf(stderr, "[KiCad compiler] manifest symbol digest failed: reference='%s'.\n",
              c->reference);
      free(b.data);
      return false;
    }
    fs_sha256_hex(asset, asset_hex);
    text_buffer_add(&b, ", \"symbol_definition_sha256\": ");
    text_buffer_json(&b, asset_hex);
    if (!canonical_ir_digest(c->footprint_asset->definition, asset)) {
      fprintf(stderr, "[KiCad compiler] manifest footprint digest failed: reference='%s'.\n",
              c->reference);
      free(b.data);
      return false;
    }
    fs_sha256_hex(asset, asset_hex);
    text_buffer_add(&b, ", \"footprint_definition_sha256\": ");
    text_buffer_json(&b, asset_hex);
    text_buffer_add(&b, "}");
  }

  text_buffer_add(&b, "\n  ],\n  \"nets\": [\n");
  for (size_t i = 0; i < model->net_count; ++i) {
    if (i)
      text_buffer_add(&b, ",\n");
    text_buffer_add(&b, "    {\"name\": ");
    text_buffer_json(&b, model->nets[i].name);

    char number[64];
    (void)snprintf(number, sizeof(number), ", \"id\": %u, \"endpoints\": %zu}",
                   model->nets[i].id, model->nets[i].endpoint_count);
    text_buffer_add(&b, number);
  }

  text_buffer_add(
      &b,
      "\n  ],\n  \"routing_status\": \"NOT_ROUTED\",\n  "
      "\"tracks_generated\": "
      "0,\n  \"vias_generated\": 0,\n  \"notes\": [\"Native KiCad files were "
      "generated in C from local library assets.\", \"No tracks or vias were "
      "generated; connectivity is not claimed.\", \"Run Copper connectivity, "
      "KiCad ERC/DRC and netlist parity before release.\"]\n}\n");
  if (b.failed) {
    free(b.data);
    return false;
  }
  char path[COMPILER_PATH_CAP];
  char copper_dir[COMPILER_PATH_CAP];
  bool ok = fs_path_join(copper_dir, sizeof(copper_dir), project_dir,
                         ".copper") == FS_OK &&
            fs_path_join(path, sizeof(path), project_dir,
                         "generation_manifest.json") == FS_OK &&
            write_atomic(path, b.data, b.length);
  if (ok) {
    char inner_path[COMPILER_PATH_CAP];
    ok = fs_path_join(inner_path, sizeof(inner_path), copper_dir,
                      "manifest.json") == FS_OK &&
         write_atomic(inner_path, b.data, b.length);
  }
  free(b.data);
  return ok;
}

typedef struct ContextIdList {
  const char **ids;
  size_t count;
  size_t capacity;
} ContextIdList;

static bool context_id_char(char c, bool nickname) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
         (!nickname && c == '+');
}

static bool context_word_boundary(char c) {
  return !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_');
}

static bool context_id_add(Arena *arena, ContextIdList *list, const char *raw,
                           size_t raw_length) {
  if (!arena || !list || !raw || raw_length == 0u || raw_length >= 400u)
    return false;
  char temp[400];
  memcpy(temp, raw, raw_length);
  temp[raw_length] = '\0';
  const char *nickname = NULL, *entry = NULL;
  if (!split_lib_id(arena, temp, &nickname, &entry))
    return false;
  char normalized[400];
  int written =
      snprintf(normalized, sizeof(normalized), "%s:%s", nickname, entry);
  if (written <= 0 || (size_t)written >= sizeof(normalized))
    return false;
  for (size_t i = 0; i < list->count; ++i)
    if (strcmp(list->ids[i], normalized) == 0)
      return true;
  if (list->count >= list->capacity)
    return false;
  list->ids[list->count] = arena_copy(arena, normalized);
  if (!list->ids[list->count])
    return false;
  ++list->count;
  return true;
}

static bool context_extract_ids(Arena *arena, const char *text, size_t length,
                                const char *keyword, ContextIdList *out) {
  size_t keyword_length = strlen(keyword);
  for (size_t i = 0; i + keyword_length < length; ++i) {
    if (i > 0u && !context_word_boundary(text[i - 1u]))
      continue;
    if (memcmp(text + i, keyword, keyword_length) != 0)
      continue;
    size_t p = i + keyword_length;
    if (p >= length || (text[p] != ' ' && text[p] != '\t' && text[p] != '\r' &&
                        text[p] != '\n'))
      continue;
    while (p < length && (text[p] == ' ' || text[p] == '\t' ||
                          text[p] == '\r' || text[p] == '\n'))
      ++p;
    size_t start = p;
    p = start;
    while (p < length && context_id_char(text[p], true))
      ++p;
    if (p >= length || text[p] != ':')
      continue;
    ++p;
    size_t entry_start = p;
    while (p < length && context_id_char(text[p], false))
      ++p;
    if (p == entry_start)
      continue;
    if (!context_id_add(arena, out, text + start, p - start))
      return false;
    i = p > i ? p - 1u : i;
  }
  for (size_t i = 1; i < out->count; ++i) {
    const char *key = out->ids[i];
    size_t j = i;
    while (j > 0u && strcmp(out->ids[j - 1u], key) > 0) {
      out->ids[j] = out->ids[j - 1u];
      --j;
    }
    out->ids[j] = key;
  }
  return true;
}

static bool context_append_i64(TextBuffer *b, int64_t value) {
  char number[48];
  int n = snprintf(number, sizeof(number), "%" PRId64, value);
  if (n <= 0 || (size_t)n >= sizeof(number))
    return false;
  text_buffer_add(b, number);
  return !b->failed;
}

static bool context_append_symbol(TextBuffer *b, const CompileAsset *asset,
                                  const char *library_path) {
  text_buffer_add(b, "    {\"id\": ");
  text_buffer_json(b, asset->lib_id);
  text_buffer_add(b, ", \"library_file\": ");
  text_buffer_json(b, library_path);
  text_buffer_add(b, ", \"pins\": [");
  SymbolPinInfo sorted[COMPILER_MAX_PINS];
  if (asset->symbol_pin_count > COMPILER_MAX_PINS)
    return false;
  memcpy(sorted, asset->symbol_pins,
         asset->symbol_pin_count * sizeof(sorted[0]));
  for (size_t i = 1; i < asset->symbol_pin_count; ++i) {
    SymbolPinInfo key = sorted[i];
    size_t j = i;
    while (j > 0u) {
      size_t a = strlen(sorted[j - 1u].number), z = strlen(key.number);
      int cmp = a < z   ? -1
                : a > z ? 1
                        : strcmp(sorted[j - 1u].number, key.number);
      if (cmp == 0)
        cmp = strcmp(sorted[j - 1u].name, key.name);
      if (cmp <= 0)
        break;
      sorted[j] = sorted[j - 1u];
      --j;
    }
    sorted[j] = key;
  }
  for (size_t i = 0; i < asset->symbol_pin_count; ++i) {
    const SymbolPinInfo *pin = &sorted[i];
    if (i)
      text_buffer_add(b, ", ");
    text_buffer_add(b, "{\"number\": ");
    text_buffer_json(b, pin->number);
    text_buffer_add(b, ", \"name\": ");
    text_buffer_json(b, pin->name);
    text_buffer_add(b, ", \"electrical_type\": ");
    text_buffer_json(b, pin->electrical_type);
    text_buffer_add(b, ", \"position_nm\": [");
    (void)context_append_i64(b, pin->x_nm);
    text_buffer_add(b, ", ");
    (void)context_append_i64(b, pin->y_nm);
    text_buffer_add(b, ", ");
    (void)context_append_i64(b, pin->angle_mdeg);
    text_buffer_add(b, "]}");
  }
  text_buffer_add(b, "]}");
  return !b->failed;
}

static bool context_append_footprint(TextBuffer *b, const CompileAsset *asset,
                                     const char *library_dir) {
  text_buffer_add(b, "    {\"id\": ");
  text_buffer_json(b, asset->lib_id);
  text_buffer_add(b, ", \"library_directory\": ");
  text_buffer_json(b, library_dir);
  text_buffer_add(b, ", \"pads\": [");
  const IRNode *pads[COMPILER_MAX_PINS];
  size_t count = 0;
  for (const IRNode *child = asset->definition->first_child; child;
       child = child->next) {
    const IRNode *head = ir_child_at(child, 0);
    if (head && text_eq(head->text, "pad")) {
      if (count >= COMPILER_MAX_PINS)
        return false;
      pads[count++] = child;
    }
  }
  for (size_t i = 1; i < count; ++i) {
    const IRNode *key = pads[i];
    const IRNode *kn = ir_child_at(key, 1);
    size_t j = i;
    while (j > 0u) {
      const IRNode *pn = ir_child_at(pads[j - 1u], 1);
      const char *a = pn && pn->text ? pn->text : "";
      const char *z = kn && kn->text ? kn->text : "";
      size_t al = strlen(a), zl = strlen(z);
      int cmp = al < zl ? -1 : al > zl ? 1 : strcmp(a, z);
      if (cmp <= 0)
        break;
      pads[j] = pads[j - 1u];
      --j;
    }
    pads[j] = key;
  }
  for (size_t i = 0; i < count; ++i) {
    const IRNode *pad = pads[i];
    const IRNode *number = ir_child_at(pad, 1);
    const IRNode *type = ir_child_at(pad, 2);
    const IRNode *shape = ir_child_at(pad, 3);
    const IRNode *at = ir_list_find(pad, "at");
    const IRNode *x = ir_child_at(at, 1), *y = ir_child_at(at, 2),
                 *angle = ir_child_at(at, 3);
    int64_t x_nm = 0, y_nm = 0, angle_mdeg = 0;
    bool has_position = x && y && ir_atom_to_nm(x, &x_nm) == IR_STATUS_OK &&
                        ir_atom_to_nm(y, &y_nm) == IR_STATUS_OK;
    if (angle && !parse_mdeg(angle, &angle_mdeg))
      return false;
    if (i)
      text_buffer_add(b, ", ");
    text_buffer_add(b, "{\"number\": ");
    text_buffer_json(b, number && number->text ? number->text : "");
    text_buffer_add(b, ", \"type\": ");
    text_buffer_json(b, type && type->text ? type->text : "unknown");
    text_buffer_add(b, ", \"shape\": ");
    text_buffer_json(b, shape && shape->text ? shape->text : "unknown");
    text_buffer_add(b, ", \"position_nm\": ");
    if (!has_position)
      text_buffer_add(b, "null");
    else {
      text_buffer_add(b, "[");
      (void)context_append_i64(b, x_nm);
      text_buffer_add(b, ", ");
      (void)context_append_i64(b, y_nm);
      text_buffer_add(b, ", ");
      (void)context_append_i64(b, angle_mdeg);
      text_buffer_add(b, "]");
    }
    text_buffer_add(b, "}");
  }
  text_buffer_add(b, "]}");
  return !b->failed;
}

CopperKicadCompileStatus copper_kicad_asset_context_write(
    Arena *arena, const char *prompt_path, const char *symbol_root,
    const char *footprint_root, const char *output_path,
    CopperKicadAssetContextResult *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (!arena || !prompt_path || !symbol_root || !footprint_root ||
      !output_path || !out)
    return COPPER_KICAD_COMPILE_ERR_ARGUMENT;
  const unsigned char *prompt = NULL;
  size_t prompt_length = 0;
  if (fs_read_file_arena(arena, prompt_path, &prompt, &prompt_length) !=
          FS_OK ||
      prompt_length == 0u || prompt_length > COMPILER_TEXT_LIMIT)
    return COPPER_KICAD_COMPILE_ERR_IO;
  ContextIdList symbols = {0}, footprints = {0};
  symbols.capacity = 128u;
  footprints.capacity = 128u;
  symbols.ids = (const char **)arena_alloc_array(arena, sizeof(*symbols.ids),
                                                 symbols.capacity);
  footprints.ids = (const char **)arena_alloc_array(
      arena, sizeof(*footprints.ids), footprints.capacity);
  if (!symbols.ids || !footprints.ids)
    return COPPER_KICAD_COMPILE_ERR_MEMORY;
  if (!context_extract_ids(arena, (const char *)prompt, prompt_length, "symbol",
                           &symbols) ||
      !context_extract_ids(arena, (const char *)prompt, prompt_length,
                           "footprint", &footprints))
    return COPPER_KICAD_COMPILE_ERR_SCHEMA;
  TextBuffer json = {0};
  text_buffer_add(
      &json,
      "{\n  \"schema\": \"copper.kicad-library-context\",\n  "
      "\"schema_version\": 2,\n  \"coordinate_units\": \"nanometres\",\n  "
      "\"angle_units\": \"millidegrees\",\n  \"source\": \"locally installed "
      "KiCad library files\",\n  \"symbols\": [\n");
  for (size_t i = 0; i < symbols.count; ++i) {
    CompileAsset asset = {0};
    if (!load_symbol_asset(arena, symbol_root, symbols.ids[i], &asset)) {
      free(json.data);
      return COPPER_KICAD_COMPILE_ERR_ASSET;
    }
    char filename[320], path[COMPILER_PATH_CAP];
    if (snprintf(filename, sizeof(filename), "%s.kicad_sym", asset.nickname) <
            0 ||
        fs_path_join(path, sizeof(path), symbol_root, filename) != FS_OK) {
      free(json.data);
      return COPPER_KICAD_COMPILE_ERR_RANGE;
    }
    if (i)
      text_buffer_add(&json, ",\n");
    if (!context_append_symbol(&json, &asset, path)) {
      free(json.data);
      return COPPER_KICAD_COMPILE_ERR_MEMORY;
    }
    out->symbol_pin_count += asset.symbol_pin_count;
  }
  text_buffer_add(&json, "\n  ],\n  \"footprints\": [\n");
  for (size_t i = 0; i < footprints.count; ++i) {
    CompileAsset asset = {0};
    if (!load_footprint_asset(arena, footprint_root, footprints.ids[i],
                              &asset)) {
      free(json.data);
      return COPPER_KICAD_COMPILE_ERR_ASSET;
    }
    char dirname[320], path[COMPILER_PATH_CAP];
    if (snprintf(dirname, sizeof(dirname), "%s.pretty", asset.nickname) < 0 ||
        fs_path_join(path, sizeof(path), footprint_root, dirname) != FS_OK) {
      free(json.data);
      return COPPER_KICAD_COMPILE_ERR_RANGE;
    }
    if (i)
      text_buffer_add(&json, ",\n");
    if (!context_append_footprint(&json, &asset, path)) {
      free(json.data);
      return COPPER_KICAD_COMPILE_ERR_SCHEMA;
    }
    out->footprint_pad_count += asset.footprint_pad_count;
  }
  text_buffer_add(&json, "\n  ],\n  \"notices\": [");
  if (symbols.count == 0u || footprints.count == 0u) {
    text_buffer_json(&json,
                     "The prompt did not declare exact symbol and footprint "
                     "IDs. Do not invent IDs or pin mappings; request "
                     "clarification or choose only explicitly provided IDs.");
  }
  text_buffer_add(&json, "],\n  \"requested_symbol_ids\": [");
  for (size_t i = 0; i < symbols.count; ++i) {
    if (i)
      text_buffer_add(&json, ", ");
    text_buffer_json(&json, symbols.ids[i]);
  }
  text_buffer_add(&json, "],\n  \"requested_footprint_ids\": [");
  for (size_t i = 0; i < footprints.count; ++i) {
    if (i)
      text_buffer_add(&json, ", ");
    text_buffer_json(&json, footprints.ids[i]);
  }
  text_buffer_add(&json, "]\n}\n");
  if (json.failed || !json.data) {
    free(json.data);
    return COPPER_KICAD_COMPILE_ERR_MEMORY;
  }
  char output_dir[COMPILER_PATH_CAP];
  size_t path_length = strlen(output_path);
  if (path_length >= sizeof(output_dir)) {
    free(json.data);
    return COPPER_KICAD_COMPILE_ERR_RANGE;
  }
  memcpy(output_dir, output_path, path_length + 1u);
  char *slash = strrchr(output_dir, '/');
  char *backslash = strrchr(output_dir, '\\');
  if (backslash && (!slash || backslash > slash))
    slash = backslash;
  if (slash) {
    if (slash == output_dir)
      slash[1] = '\0';
    else
      *slash = '\0';
    if (fs_create_directories(output_dir) != FS_OK) {
      free(json.data);
      return COPPER_KICAD_COMPILE_ERR_IO;
    }
  }
  FsStatus write_status =
      fs_write_file_atomic_replace(output_path, json.data, json.length);
  free(json.data);
  if (write_status != FS_OK)
    return COPPER_KICAD_COMPILE_ERR_WRITE;
  out->symbol_count = symbols.count;
  out->footprint_count = footprints.count;
  out->output_path = arena_copy(arena, output_path);
  return out->output_path ? COPPER_KICAD_COMPILE_OK
                          : COPPER_KICAD_COMPILE_ERR_MEMORY;
}

const char *copper_kicad_compile_status_name(CopperKicadCompileStatus status) {
  switch (status) {
  case COPPER_KICAD_COMPILE_OK:
    return "ok";
  case COPPER_KICAD_COMPILE_ERR_ARGUMENT:
    return "argument_error";
  case COPPER_KICAD_COMPILE_ERR_IO:
    return "io_error";
  case COPPER_KICAD_COMPILE_ERR_JSON:
    return "json_error";
  case COPPER_KICAD_COMPILE_ERR_SCHEMA:
    return "schema_error";
  case COPPER_KICAD_COMPILE_ERR_ASSET:
    return "asset_error";
  case COPPER_KICAD_COMPILE_ERR_MAPPING:
    return "mapping_error";
  case COPPER_KICAD_COMPILE_ERR_RANGE:
    return "range_error";
  case COPPER_KICAD_COMPILE_ERR_MEMORY:
    return "memory_error";
  case COPPER_KICAD_COMPILE_ERR_EXISTS:
    return "already_exists";
  case COPPER_KICAD_COMPILE_ERR_WRITE:
    return "write_error";
  case COPPER_KICAD_COMPILE_ERR_INTEGRITY:
    return "integrity_error";
  default:
    return "unknown";
  }
}

static CopperKicadCompileStatus
compile_bytes(Arena *arena, const CopperKicadCompileOptions *options,
              const unsigned char *raw, size_t raw_length,
              CopperKicadCompileResult *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (!arena || !options || !out || !raw || raw_length == 0u ||
      !options->output_parent || !options->symbol_root ||
      !options->footprint_root) {
    if (out) {
      out->status = COPPER_KICAD_COMPILE_ERR_ARGUMENT;
      out->message = "Compiler input, output parent, asset roots and output "
                     "structure are required.";
    }
    return COPPER_KICAD_COMPILE_ERR_ARGUMENT;
  }
  if (raw_length > COMPILER_TEXT_LIMIT) {
    out->status = COPPER_KICAD_COMPILE_ERR_RANGE;
    out->message = "Compiler intent exceeds the 32 MiB limit.";
    return out->status;
  }
  uint32_t max_components = options->maximum_components
                                ? options->maximum_components
                                : COMPILER_MAX_COMPONENTS;
  if (max_components > COMPILER_MAX_COMPONENTS)
    max_components = COMPILER_MAX_COMPONENTS;
  CompileModel model;
  memset(&model, 0, sizeof(model));
  CopperJsonDocument doc;
  if (!compile_parse_intent(arena, (const char *)raw, raw_length,
                            max_components, &model, &doc)) {
    out->status = COPPER_KICAD_COMPILE_ERR_SCHEMA;
    out->message = "Intent JSON does not satisfy the supported compiler-v1 "
                   "schema, ranges, or net endpoint rules.";
    return out->status;
  }
  unsigned char seed[32], intent_digest[32];
  fs_sha256_digest(raw, raw_length, intent_digest);
  qsort(model.components, model.component_count, sizeof(*model.components),
        component_order);
  for (size_t i = 0; i < model.component_count; ++i)
    qsort(model.components[i].pins, model.components[i].pin_count,
          sizeof(*model.components[i].pins), pin_order);
  CompileAsset *symbol_assets = (CompileAsset *)arena_alloc_array(
      arena, sizeof(*symbol_assets), model.component_count+1u);
  CompileAsset *footprint_assets = (CompileAsset *)arena_alloc_array(
      arena, sizeof(*footprint_assets), model.component_count);
  if (!symbol_assets || !footprint_assets) {
    out->status = COPPER_KICAD_COMPILE_ERR_MEMORY;
    out->message = "Asset cache allocation failed.";
    return out->status;
  }
  memset(symbol_assets, 0, sizeof(*symbol_assets) * (model.component_count+1u));
  memset(footprint_assets, 0,
         sizeof(*footprint_assets) * model.component_count);
  size_t symbol_count = 0, footprint_count = 0, pad_count = 0;
  for (size_t i = 0; i < model.component_count; ++i) {
    CompileComponent *c = &model.components[i];
    CompileAsset *s = asset_find(symbol_assets, symbol_count, c->symbol_id);
    if (!s) {
      s = &symbol_assets[symbol_count];
      if (!load_symbol_asset(arena, options->symbol_root, c->symbol_id, s)) {
        out->status = COPPER_KICAD_COMPILE_ERR_ASSET;
        out->message = "Symbol library entry missing, malformed, inherited, or "
                       "unsupported multi-unit.";
        return out->status;
      }
      ++symbol_count;
    }
    CompileAsset *f =
        asset_find(footprint_assets, footprint_count, c->footprint_id);
    if (!f) {
      f = &footprint_assets[footprint_count];
      if (!load_footprint_asset(arena, options->footprint_root, c->footprint_id,
                                f)) {
        out->status = COPPER_KICAD_COMPILE_ERR_ASSET;
        out->message = "Footprint library entry missing, malformed, has "
                       "duplicate pads, or exceeds the v1 pad limit.";
        return out->status;
      }
      ++footprint_count;
    }
    if (!validate_component_assets(c, s, f)) {
      out->status = COPPER_KICAD_COMPILE_ERR_MAPPING;
      out->message = "Explicit symbol-pin and footprint-pad mapping does not "
                     "exactly cover both native assets.";
      return out->status;
    }
    pad_count += f->footprint_pad_count;
  }

  if(model.external_power_count) {
    CompileAsset *flag=&symbol_assets[symbol_count];
    if(!load_symbol_asset(arena,options->symbol_root,"power:PWR_FLAG",flag)||flag->symbol_pin_count!=1u||!text_eq(flag->symbol_pins[0].electrical_type,"power_out")) {
      out->status=COPPER_KICAD_COMPILE_ERR_ASSET;
      out->message="Explicit external power requires the real power:PWR_FLAG asset with one power_out pin.";
      return out->status;
    }
    model.power_flag=flag;++symbol_count;
  }
  if (!canonical_design_digest(&model, seed)) {
    out->status = COPPER_KICAD_COMPILE_ERR_MEMORY;
    out->message = "Canonical design digest construction failed.";
    return out->status;
  }
  char project_dir[COMPILER_PATH_CAP];
  char project_file[COMPILER_PATH_CAP], schematic_path[COMPILER_PATH_CAP],
      board_path[COMPILER_PATH_CAP];
  char copper_dir[COMPILER_PATH_CAP], intent_copy[COMPILER_PATH_CAP],
      manifest_path[COMPILER_PATH_CAP];
  if (fs_path_join(project_dir, sizeof(project_dir), options->output_parent,
                   model.name) != FS_OK) {
    out->status = COPPER_KICAD_COMPILE_ERR_RANGE;
    out->message = "Project output path is too long.";
    return out->status;
  }
  if (fs_directory_exists(project_dir) || fs_file_exists(project_dir)) {
    out->status = COPPER_KICAD_COMPILE_ERR_EXISTS;
    out->message = "Project output already exists; select another project name "
                   "or remove it explicitly.";
    return out->status;
  }
  if (fs_create_directories(options->output_parent) != FS_OK ||
      fs_create_directory(project_dir) != FS_OK ||
      fs_path_join(copper_dir, sizeof(copper_dir), project_dir, ".copper") !=
          FS_OK ||
      fs_create_directory(copper_dir) != FS_OK) {
    out->status = COPPER_KICAD_COMPILE_ERR_IO;
    out->message = "Could not create project output directories.";
    return out->status;
  }
  char schematic_filename[256];
  char filename[256];
  (void)snprintf(schematic_filename, sizeof(schematic_filename), "%s.kicad_sch",
                 model.name);
  if (fs_path_join(schematic_path, sizeof(schematic_path), project_dir,
                   schematic_filename) != FS_OK)
    return COPPER_KICAD_COMPILE_ERR_RANGE;
  (void)snprintf(filename, sizeof(filename), "%s.kicad_pcb", model.name);
  if (fs_path_join(board_path, sizeof(board_path), project_dir, filename) !=
      FS_OK)
    return COPPER_KICAD_COMPILE_ERR_RANGE;
  (void)snprintf(filename, sizeof(filename), "%s.kicad_pro", model.name);
  if (fs_path_join(project_file, sizeof(project_file), project_dir, filename) !=
      FS_OK)
    return COPPER_KICAD_COMPILE_ERR_RANGE;
  if (fs_path_join(intent_copy, sizeof(intent_copy), copper_dir,
                   "intent.json") != FS_OK ||
      fs_path_join(manifest_path, sizeof(manifest_path), project_dir,
                   "generation_manifest.json") != FS_OK)
    return COPPER_KICAD_COMPILE_ERR_RANGE;

  char *schematic_text = NULL, *board_text = NULL;
  size_t schematic_length = 0, board_length = 0;
  if (!make_schematic(arena, &model, symbol_assets, symbol_count, seed,
                      &schematic_text, &schematic_length)) {
    out->status = COPPER_KICAD_COMPILE_ERR_MEMORY;
    out->message = "Native KiCad schematic construction failed.";
    return out->status;
  }
  if (!make_board(arena, &model, seed, schematic_filename, &board_text,
                  &board_length)) {
    ir_string_free(schematic_text);
    out->status = COPPER_KICAD_COMPILE_ERR_MEMORY;
    out->message = "Native KiCad PCB construction failed.";
    return out->status;
  }
  char *project_json = NULL;
  size_t project_json_length = 0u;
  char project_filename[256];
  (void)snprintf(project_filename, sizeof(project_filename), "%s.kicad_pro", model.name);
  bool project_json_ok = make_project_json(&model, project_filename,
                                           &project_json, &project_json_length);
  bool writes_ok = project_json_ok;
  if (!project_json_ok)
    fprintf(stderr, "[KiCad compiler] project JSON construction failed.\n");
  if (writes_ok &&
      !write_atomic(schematic_path, schematic_text, schematic_length))
    writes_ok = false;
  if (writes_ok && !write_atomic(board_path, board_text, board_length))
    writes_ok = false;
  if (writes_ok &&
      !write_atomic(project_file, project_json, project_json_length))
    writes_ok = false;
  if (writes_ok && !write_atomic(intent_copy, (const char *)raw, raw_length))
    writes_ok = false;
  if (writes_ok &&
      !write_local_libraries(arena, project_dir, options->symbol_root,
                             symbol_assets, symbol_count, true)) {
    fprintf(stderr,
            "[KiCad compiler] project-local symbol library snapshot failed (source='%s').\n",
            options->symbol_root);
    writes_ok = false;
  }
  if (writes_ok &&
      !write_local_libraries(arena, project_dir, options->footprint_root,
                             footprint_assets, footprint_count, false)) {
    fprintf(stderr,
            "[KiCad compiler] project-local footprint library snapshot failed (source='%s').\n",
            options->footprint_root);
    writes_ok = false;
  }
#ifdef COPPER_TESTING
  if (writes_ok &&
      !apply_test_readback_fault(schematic_path, board_path))
    writes_ok = false;
#endif
  bool roundtrip_ok =
      writes_ok && verify_generated_roundtrip(
                       &model, schematic_path, board_path, schematic_text,
                       schematic_length, board_text, board_length) &&
      verify_project_json_roundtrip(arena, project_file, &model);
  ir_string_free(schematic_text);
  ir_string_free(board_text);
  free(project_json);
  if (writes_ok && !roundtrip_ok) {
    out->status = COPPER_KICAD_COMPILE_ERR_WRITE;
    out->message =
        "Native generated-file round-trip failed; no manifest published.";
    return out->status;
  }
  if (!writes_ok) {
    out->status = COPPER_KICAD_COMPILE_ERR_WRITE;
    out->message = "One or more generated files could not be written atomically; see the preceding compiler/filesystem diagnostic.";
    return out->status;
  }
  if (!write_manifest(&model, seed, intent_digest, project_dir, schematic_path,
                      board_path, project_file, intent_copy)) {
    fprintf(stderr,
            "[KiCad compiler] manifest publication failed after generated files were written: project='%s'.\n",
            project_dir);
    out->status = COPPER_KICAD_COMPILE_ERR_WRITE;
    out->message = "Generated files were written, but manifest hashing or publication failed.";
    return out->status;
  }
  char hex[65];
  fs_sha256_hex(intent_digest, hex);
  out->status = COPPER_KICAD_COMPILE_OK;
  out->project_name = model.name;
  out->project_directory = arena_copy(arena, project_dir);
  out->schematic_path = arena_copy(arena, schematic_path);
  out->board_path = arena_copy(arena, board_path);
  out->project_file_path = arena_copy(arena, project_file);
  out->manifest_path = arena_copy(arena, manifest_path);
  out->intent_hash_sha256 = arena_copy(arena, hex);
  fs_sha256_hex(seed, hex);
  out->design_hash_sha256 = arena_copy(arena, hex);
  out->component_count = model.component_count;
  out->pad_count = pad_count;
  out->net_count = model.net_count;
  out->no_connect_count = model.no_connect_count;
  out->two_layer_board = true;
  out->routing_generated = false;
  out->message = "Native C KiCad project generated; PCB has not been routed or "
                 "electrically validated.";
  if (!out->project_directory || !out->schematic_path || !out->board_path ||
      !out->project_file_path || !out->manifest_path ||
      !out->intent_hash_sha256 || !out->design_hash_sha256) {
    out->status = COPPER_KICAD_COMPILE_ERR_MEMORY;
    out->message = "Output path allocation failed after file generation.";
  }
  return out->status;
}

CopperKicadCompileStatus
copper_kicad_design_compile(Arena *arena,
                            const CopperKicadCompileOptions *options,
                            CopperKicadCompileResult *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (arena == NULL || options == NULL || out == NULL ||
      options->intent_path == NULL || options->intent_path[0] == '\0' ||
      options->output_parent == NULL || options->symbol_root == NULL ||
      options->footprint_root == NULL) {
    if (out) {
      out->status = COPPER_KICAD_COMPILE_ERR_ARGUMENT;
      out->message = "File intent path, output parent, asset roots and output "
                     "structure are required.";
    }
    return COPPER_KICAD_COMPILE_ERR_ARGUMENT;
  }
  const unsigned char *raw = NULL;
  size_t raw_length = 0u;
  if (fs_read_file_arena(arena, options->intent_path, &raw, &raw_length) !=
      FS_OK) {
    out->status = COPPER_KICAD_COMPILE_ERR_IO;
    out->message = "Could not read compiler intent JSON.";
    return out->status;
  }
  return compile_bytes(arena, options, raw, raw_length, out);
}

static bool manifest_expected_file_hash(const CopperJsonDocument *doc,
                                        size_t hashes_token, const char *key,
                                        Arena *arena, const char **out_hex) {
  const char *hex = json_string(doc, hashes_token, key, arena);

  if (!hex || strlen(hex) != 64u)
    return false;

  *out_hex = hex;
  return true;
}

static bool manifest_hash_file_matches(const char *path,
                                       const char *expected_hex) {
  char actual_hex[65];

  return path && expected_hex && strlen(expected_hex) == 64u &&
         fs_sha256_file_hex(path, actual_hex) == FS_OK &&
         strcmp(actual_hex, expected_hex) == 0;
}

CopperKicadCompileStatus
copper_kicad_compile_manifest_verify(Arena *arena, const char *manifest_path,
                                     const CopperKicadCompileResult *compiled,
                                     CopperKicadManifestVerifyResult *out) {
  const unsigned char *manifest_bytes = NULL;
  size_t manifest_length = 0u;

  CopperJsonDocument doc;
  CopperJsonError error;

  char intent_copy_path[FS_PATH_MAX];

  bool within_project = false;
  int64_t schema_version = 0;

  if (out)
    memset(out, 0, sizeof(*out));

  if (!arena || !manifest_path || !manifest_path[0] || !compiled || !out ||
      !compiled->project_directory || !compiled->schematic_path ||
      !compiled->board_path || !compiled->project_file_path ||
      !compiled->intent_hash_sha256 || !compiled->design_hash_sha256) {
    if (out) {
      out->status = COPPER_KICAD_COMPILE_ERR_ARGUMENT;
      out->message = "Manifest verification requires a complete compile "
                     "result and paths.";
    }

    return COPPER_KICAD_COMPILE_ERR_ARGUMENT;
  }

  if (fs_path_is_within(manifest_path, compiled->project_directory,
                        &within_project) != FS_OK ||
      !within_project ||
      fs_path_join(intent_copy_path, sizeof(intent_copy_path),
                   compiled->project_directory,
                   ".copper/intent.json") != FS_OK) {
    out->status = COPPER_KICAD_COMPILE_ERR_ARGUMENT;
    out->message =
        "Manifest or generated intent path is outside the compiled project.";

    return out->status;
  }

  if (fs_read_file_arena(arena, manifest_path, &manifest_bytes,
                         &manifest_length) != FS_OK) {
    out->status = COPPER_KICAD_COMPILE_ERR_IO;
    out->message = "Could not read generation manifest.";

    return out->status;
  }

  if (copper_json_parse(arena, (const char *)manifest_bytes, manifest_length,
                        &doc, &error) != COPPER_JSON_OK ||
      doc.root == COPPER_JSON_NO_TOKEN ||
      doc.tokens[doc.root].type != COPPER_JSON_OBJECT) {
    out->status = COPPER_KICAD_COMPILE_ERR_SCHEMA;
    out->message = "Generation manifest is not valid JSON.";

    return out->status;
  }

  const char *schema = json_string(&doc, doc.root, "schema", arena);

  const char *project = json_string(&doc, doc.root, "project", arena);

  const char *design_sha = json_string(&doc, doc.root, "design_sha256", arena);

  const char *intent_sha = json_string(&doc, doc.root, "intent_sha256", arena);

  const char *compiler = json_string(&doc, doc.root, "compiler", arena);

  const char *compiler_version =
      json_string(&doc, doc.root, "compiler_version", arena);

  const char *native_roundtrip =
      json_string(&doc, doc.root, "native_roundtrip", arena);

  const char *kicad_oracle = json_string(&doc, doc.root, "kicad_oracle", arena);

  const char *routing_status =
      json_string(&doc, doc.root, "routing_status", arena);

  size_t version_token =
      copper_json_object_get(&doc, doc.root, "schema_version");

  size_t hashes_token = copper_json_object_get(&doc, doc.root, "file_sha256");

  size_t identity_token = copper_json_object_get(&doc, doc.root, "identity");

  size_t manufacturing_token =
      copper_json_object_get(&doc, doc.root, "manufacturing_ready");

  bool manufacturing_ready = true;

  if (!schema || strcmp(schema, "copper.design-compile-manifest") != 0 ||
      !project ||
      (compiled->project_name &&
       strcmp(project, compiled->project_name) != 0) ||
      !design_sha || strlen(design_sha) != 64u || !intent_sha ||
      strlen(intent_sha) != 64u || !compiler || !compiler_version ||
      !native_roundtrip || !kicad_oracle || !routing_status ||
      version_token == COPPER_JSON_NO_TOKEN ||
      !copper_json_token_i64(&doc, version_token, &schema_version) ||
      schema_version != 3 || hashes_token == COPPER_JSON_NO_TOKEN ||
      doc.tokens[hashes_token].type != COPPER_JSON_OBJECT ||
      identity_token == COPPER_JSON_NO_TOKEN ||
      doc.tokens[identity_token].type != COPPER_JSON_OBJECT ||
      manufacturing_token == COPPER_JSON_NO_TOKEN ||
      !copper_json_token_bool(&doc, manufacturing_token,
                              &manufacturing_ready)) {
    out->status = COPPER_KICAD_COMPILE_ERR_SCHEMA;
    out->message =
        "Generation manifest is missing required schema or identity fields.";

    return out->status;
  }

  const char *file_schematic = NULL;
  const char *file_pcb = NULL;
  const char *file_project = NULL;
  const char *file_intent = NULL;

  const char *semantic_sha =
      json_string(&doc, identity_token, "semantic_design_sha256", arena);

  const char *revision_sha =
      json_string(&doc, identity_token, "revision_sha256", arena);

  const char *artifact_set_sha =
      json_string(&doc, identity_token, "artifact_set_sha256", arena);

  const char *evidence_sha =
      json_string(&doc, identity_token, "evidence_sha256", arena);

  if (!manifest_expected_file_hash(&doc, hashes_token, "schematic", arena,
                                   &file_schematic) ||
      !manifest_expected_file_hash(&doc, hashes_token, "pcb", arena,
                                   &file_pcb) ||
      !manifest_expected_file_hash(&doc, hashes_token, "project", arena,
                                   &file_project) ||
      !manifest_expected_file_hash(&doc, hashes_token, ".copper/intent.json",
                                   arena, &file_intent) ||
      !semantic_sha || !revision_sha || !artifact_set_sha || !evidence_sha ||
      strlen(semantic_sha) != 64u || strlen(revision_sha) != 64u ||
      strlen(artifact_set_sha) != 64u || strlen(evidence_sha) != 64u) {
    out->status = COPPER_KICAD_COMPILE_ERR_SCHEMA;
    out->message = "Generation manifest has incomplete hash records.";

    return out->status;
  }

  out->checked_file_count = 4u;

  if (!manifest_hash_file_matches(compiled->schematic_path, file_schematic))
    ++out->mismatched_file_count;

  if (!manifest_hash_file_matches(compiled->board_path, file_pcb))
    ++out->mismatched_file_count;

  if (!manifest_hash_file_matches(compiled->project_file_path, file_project))
    ++out->mismatched_file_count;

  if (!manifest_hash_file_matches(intent_copy_path, file_intent))
    ++out->mismatched_file_count;

  if (strcmp(design_sha, compiled->design_hash_sha256) != 0 ||
      strcmp(intent_sha, compiled->intent_hash_sha256) != 0 ||
      strcmp(semantic_sha, design_sha) != 0) {
    ++out->mismatched_identity_count;
  }

  char expected_revision[65];
  char expected_artifact_set[65];
  char expected_evidence[65];

  if (!make_manifest_identity_hashes(
          semantic_sha, intent_sha, compiler, compiler_version, file_schematic,
          file_pcb, file_project, file_intent, native_roundtrip, kicad_oracle,
          manufacturing_ready, routing_status, expected_revision,
          expected_artifact_set, expected_evidence) ||
      strcmp(expected_revision, revision_sha) != 0 ||
      strcmp(expected_artifact_set, artifact_set_sha) != 0 ||
      strcmp(expected_evidence, evidence_sha) != 0) {
    ++out->mismatched_identity_count;
  }

  out->complete = true;
  out->passed =
      out->mismatched_file_count == 0u && out->mismatched_identity_count == 0u;

  if (!out->passed) {
    out->status = COPPER_KICAD_COMPILE_ERR_INTEGRITY;
    out->message =
        "Generated files or manifest identity hashes no longer match.";

    return out->status;
  }

  out->status = COPPER_KICAD_COMPILE_OK;
  out->message = "Generated files and manifest identities match.";

  return out->status;
}

CopperKicadCompileStatus copper_kicad_design_compile_json(
    Arena *arena, const CopperKicadCompileOptions *options,
    const char *intent_json, size_t intent_json_length,
    CopperKicadCompileResult *out) {
  if (out)
    memset(out, 0, sizeof(*out));
  if (arena == NULL || options == NULL || out == NULL || intent_json == NULL ||
      intent_json_length == 0u || options->output_parent == NULL ||
      options->symbol_root == NULL || options->footprint_root == NULL) {
    if (out) {
      out->status = COPPER_KICAD_COMPILE_ERR_ARGUMENT;
      out->message = "In-memory intent JSON, output parent, asset roots and "
                     "output structure are required.";
    }
    return COPPER_KICAD_COMPILE_ERR_ARGUMENT;
  }
  return compile_bytes(arena, options, (const unsigned char *)intent_json,
                       intent_json_length, out);
}
