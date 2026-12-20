#ifdef NDEBUG
#undef NDEBUG
#endif
#include "IR.h"
#include "board.h"
#include "filesystem.h"
#include "kicad_design_compiler.h"
#include "schematic.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef COPPER_TEST_SOURCE_DIR
#define COPPER_TEST_SOURCE_DIR "."
#endif

static void read_text(const char *path, char **out, size_t *out_len) {
  void *data = NULL;
  size_t size = 0;
  assert(fs_read_file(path, &data, &size) == FS_OK);
  *out = (char *)data;
  *out_len = size;
}

static size_t child_position(const IRNode *parent, const IRNode *needle) {
  size_t index = 0u;
  if (!parent || parent->kind != IR_NODE_LIST || !needle)
    return SIZE_MAX;
  for (const IRNode *child = parent->first_child; child;
       child = child->next, ++index)
    if (child == needle)
      return index;
  return SIZE_MAX;
}

static bool node_is_atom_text(const IRNode *node, const char *expected) {
  return node && (node->kind == IR_NODE_ATOM || node->kind == IR_NODE_STRING) &&
         node->text && expected && strcmp(node->text, expected) == 0;
}

static bool list_head_is(const IRNode *node, const char *expected) {
  return node && node->kind == IR_NODE_LIST &&
         node_is_atom_text(ir_list_head(node), expected);
}

static const IRNode *find_atom_child(const IRNode *list, const char *expected) {
  if (!list || list->kind != IR_NODE_LIST || !expected)
    return NULL;
  for (const IRNode *child = list->first_child; child; child = child->next)
    if (node_is_atom_text(child, expected) && child->kind == IR_NODE_ATOM)
      return child;
  return NULL;
}

static void assert_kicad_effects_hide_is_atom(const IRNode *property) {
  const IRNode *effects = ir_list_find(property, "effects");
  assert(effects != NULL);
  assert(find_atom_child(effects, "hide") != NULL);
  assert(ir_list_find(effects, "hide") == NULL);
}

static void
test_kicad9_schematic_serialization_contract(Arena *arena,
                                             const char *schematic_path) {
  IRError error = {0};
  IRNode *root = ir_parse_file(arena, schematic_path, &error);
  assert(root != NULL);
  assert(node_is_atom_text(ir_list_head(root), "kicad_sch"));

  /* The root sheet instance is sheet_instances -> path -> page. */
  const IRNode *sheet_instances = ir_list_find(root, "sheet_instances");
  const IRNode *sheet_path = ir_list_find(sheet_instances, "path");
  const IRNode *page = ir_list_find(sheet_path, "page");
  assert(sheet_instances && sheet_path && page);
  assert(ir_list_length(sheet_instances) == 2u);
  assert(ir_list_length(sheet_path) == 3u);
  assert(node_is_atom_text(ir_child_at(sheet_path, 1u), "/"));
  assert(node_is_atom_text(ir_child_at(page, 1u), "1"));
  assert(ir_list_find(sheet_instances, "page") == NULL);

  const IRNode *lib_symbols = ir_list_find(root, "lib_symbols");
  const IRNode *lib_symbol =
      ir_list_find_named(lib_symbols, "symbol", "Device:R");
  assert(lib_symbol != NULL);

  /* KiCad's grammar is (pin_numbers hide), not (pin_numbers (hide yes)). */
  const IRNode *pin_numbers = ir_list_find(lib_symbol, "pin_numbers");
  assert(pin_numbers && ir_list_length(pin_numbers) == 2u);
  assert(node_is_atom_text(ir_child_at(pin_numbers, 1u), "hide"));

  /* The KiCad 9 Device:R library uses (pin_names (offset 0)). */
  const IRNode *pin_names = ir_list_find(lib_symbol, "pin_names");
  const IRNode *offset = ir_child_at(pin_names, 1u);
  assert(pin_names && offset && offset->kind == IR_NODE_LIST);
  assert(node_is_atom_text(ir_list_head(offset), "offset"));
  assert(node_is_atom_text(ir_child_at(offset, 1u), "0"));
  assert(ir_list_length(offset) == 2u);

  const IRNode *exclude_from_sim = ir_list_find(lib_symbol, "exclude_from_sim");
  const IRNode *in_bom = ir_list_find(lib_symbol, "in_bom");
  const IRNode *on_board = ir_list_find(lib_symbol, "on_board");
  const IRNode *datasheet =
      ir_list_find_named(lib_symbol, "property", "Datasheet");
  const IRNode *first_property = ir_list_find(lib_symbol, "property");
  const IRNode *first_unit = NULL;
  for (const IRNode *child = lib_symbol->first_child; child;
       child = child->next) {
    const IRNode *head = ir_list_head(child);
    if (head && node_is_atom_text(head, "symbol")) {
      first_unit = child;
      break;
    }
  }
  assert(exclude_from_sim && in_bom && on_board && datasheet &&
         first_property && first_unit);
  const IRNode *library_footprint_property =
      ir_list_find_named(lib_symbol, "property", "Footprint");
  assert(library_footprint_property != NULL);
  assert(node_is_atom_text(ir_child_at(library_footprint_property, 2u), ""));
  assert_kicad_effects_hide_is_atom(library_footprint_property);
  assert_kicad_effects_hide_is_atom(datasheet);
  assert(node_is_atom_text(ir_child_at(exclude_from_sim, 1u), "no"));
  assert(node_is_atom_text(ir_child_at(in_bom, 1u), "yes"));
  assert(node_is_atom_text(ir_child_at(on_board, 1u), "yes"));

  const IRNode *reference_property =
      ir_list_find_named(lib_symbol, "property", "Reference");
  const IRNode *value_property =
      ir_list_find_named(lib_symbol, "property", "Value");
  const IRNode *reference_at = ir_list_find(reference_property, "at");
  const IRNode *value_at = ir_list_find(value_property, "at");
  assert(reference_at && value_at);
  assert(node_is_atom_text(ir_child_at(reference_at, 1u), "2.032"));
  assert(node_is_atom_text(ir_child_at(reference_at, 2u), "0"));
  assert(node_is_atom_text(ir_child_at(reference_at, 3u), "90"));
  assert(node_is_atom_text(ir_child_at(value_at, 1u), "0"));
  assert(node_is_atom_text(ir_child_at(value_at, 2u), "0"));
  assert(node_is_atom_text(ir_child_at(value_at, 3u), "90"));

  const IRNode *body_unit = ir_list_find_named(lib_symbol, "symbol", "R_0_1");
  const IRNode *rectangle = ir_list_find(body_unit, "rectangle");
  const IRNode *rectangle_start = ir_list_find(rectangle, "start");
  const IRNode *rectangle_end = ir_list_find(rectangle, "end");
  assert(body_unit && rectangle && rectangle_start && rectangle_end);
  assert(node_is_atom_text(ir_child_at(rectangle_start, 1u), "-1.016"));
  assert(node_is_atom_text(ir_child_at(rectangle_start, 2u), "-2.54"));
  assert(node_is_atom_text(ir_child_at(rectangle_end, 1u), "1.016"));
  assert(node_is_atom_text(ir_child_at(rectangle_end, 2u), "2.54"));

  const IRNode *electrical_unit =
      ir_list_find_named(lib_symbol, "symbol", "R_1_1");
  assert(electrical_unit != NULL);
  size_t electrical_pin_count = 0u;
  for (const IRNode *child = electrical_unit->first_child; child;
       child = child->next) {
    if (!list_head_is(child, "pin"))
      continue;
    const IRNode *at = ir_list_find(child, "at");
    const IRNode *number = ir_list_find(child, "number");
    assert(at && number);
    assert(node_is_atom_text(ir_child_at(at, 1u), "0"));
    if (node_is_atom_text(ir_child_at(number, 1u), "1"))
      assert(node_is_atom_text(ir_child_at(at, 2u), "3.81"));
    else if (node_is_atom_text(ir_child_at(number, 1u), "2"))
      assert(node_is_atom_text(ir_child_at(at, 2u), "-3.81"));
    else
      assert(false && "Device:R must contain only pins 1 and 2");
    ++electrical_pin_count;
  }
  assert(electrical_pin_count == 2u);

  const IRNode *first_instance_symbol = NULL;
  for (const IRNode *child = root->first_child; child; child = child->next) {
    if (list_head_is(child, "symbol")) {
      const IRNode *lib_id = ir_list_find(child, "lib_id");
      const IRNode *id_value = ir_child_at(lib_id, 1u);
      if (id_value && node_is_atom_text(id_value, "Device:R")) {
        first_instance_symbol = child;
        break;
      }
    }
  }
  assert(first_instance_symbol != NULL);
  const IRNode *instance_footprint =
      ir_list_find_named(first_instance_symbol, "property", "Footprint");
  const IRNode *instance_datasheet =
      ir_list_find_named(first_instance_symbol, "property", "Datasheet");
  assert(instance_footprint && instance_datasheet);
  assert_kicad_effects_hide_is_atom(instance_footprint);
  assert_kicad_effects_hide_is_atom(instance_datasheet);

  /* Header flags precede all library properties; properties precede units. */
  size_t pin_numbers_pos = child_position(lib_symbol, pin_numbers);
  size_t pin_names_pos = child_position(lib_symbol, pin_names);
  size_t exclude_pos = child_position(lib_symbol, exclude_from_sim);
  size_t in_bom_pos = child_position(lib_symbol, in_bom);
  size_t on_board_pos = child_position(lib_symbol, on_board);
  size_t property_pos = child_position(lib_symbol, first_property);
  size_t unit_pos = child_position(lib_symbol, first_unit);
  assert(pin_numbers_pos < pin_names_pos);
  assert(pin_names_pos < exclude_pos);
  assert(exclude_pos < in_bom_pos);
  assert(in_bom_pos < on_board_pos);
  assert(on_board_pos < property_pos);
  assert(property_pos < unit_pos);
}

#ifdef COPPER_TESTING
static void assert_pre_manifest_readback_fault_rejected(
    Arena *arena, const CopperKicadCompileOptions *base_options,
    const char *current_dir, CopperKicadTestReadbackFault fault,
    const char *folder_name) {
  char output_parent[FS_PATH_MAX];
  char project_dir[FS_PATH_MAX];
  char manifest_path[FS_PATH_MAX];

  assert(fs_path_join(output_parent, sizeof(output_parent), current_dir,
                      folder_name) == FS_OK);
  (void)fs_remove_tree(output_parent);
  assert(fs_create_directories(output_parent) == FS_OK);
  assert(fs_path_join(project_dir, sizeof(project_dir), output_parent,
                      "CopperCompilerFixture") == FS_OK);
  assert(fs_path_join(manifest_path, sizeof(manifest_path), project_dir,
                      "generation_manifest.json") == FS_OK);

  CopperKicadCompileOptions options = *base_options;
  options.output_parent = output_parent;
  CopperKicadCompileResult result;
  copper_kicad_test_inject_readback_fault_once(fault);
  CopperKicadCompileStatus status =
      copper_kicad_design_compile(arena, &options, &result);

  assert(status == COPPER_KICAD_COMPILE_ERR_WRITE);
  assert(result.status == COPPER_KICAD_COMPILE_ERR_WRITE);
  assert(!fs_file_exists(manifest_path));
  (void)fs_remove_tree(output_parent);
}
#endif

static void test_native_c_compiler_round_trip(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  char fixture[FS_PATH_MAX];
  char intent_path[FS_PATH_MAX];
  char output_parent[FS_PATH_MAX];
  char symbols_root[FS_PATH_MAX];
  char footprints_root[FS_PATH_MAX];
  char current[FS_PATH_MAX];
  assert(fs_get_current_directory(current, sizeof(current)) == FS_OK);
  assert(fs_path_join(fixture, sizeof(fixture), COPPER_TEST_SOURCE_DIR,
                      "tests/fixture_design_intent.json") == FS_OK);
  assert(fs_path_join(
             symbols_root, sizeof(symbols_root), COPPER_TEST_SOURCE_DIR,
             "tests/fixtures/catalogue_resolution/kicad/symbols") == FS_OK);
  assert(fs_path_join(
             footprints_root, sizeof(footprints_root), COPPER_TEST_SOURCE_DIR,
             "tests/fixtures/catalogue_resolution/kicad/footprints") == FS_OK);
  assert(fs_path_join(output_parent, sizeof(output_parent), current,
                      "copper_native_compile_test_out") == FS_OK);
  (void)fs_remove_tree(output_parent);
  assert(fs_create_directories(output_parent) == FS_OK);
  intent_path[0] = '\0';
  assert(fs_path_absolute(intent_path, sizeof(intent_path), fixture) == FS_OK);

  CopperKicadCompileOptions options;
  memset(&options, 0, sizeof(options));
  options.intent_path = intent_path;
  options.output_parent = output_parent;
  options.symbol_root = symbols_root;
  options.footprint_root = footprints_root;
  CopperKicadCompileResult result;
  assert(copper_kicad_design_compile(&arena, &options, &result) ==
         COPPER_KICAD_COMPILE_OK);
  assert(result.component_count == 2u);
  assert(result.pad_count == 4u);
  assert(result.net_count == 2u);
  assert(result.no_connect_count == 0u);
  assert(!result.routing_generated);
#ifdef COPPER_TESTING
  assert_pre_manifest_readback_fault_rejected(
      &arena, &options, current, COPPER_KICAD_TEST_READBACK_FAULT_SCHEMATIC,
      "copper_readback_fault_schematic");
  assert_pre_manifest_readback_fault_rejected(
      &arena, &options, current, COPPER_KICAD_TEST_READBACK_FAULT_BOARD,
      "copper_readback_fault_board");
#endif
  assert(fs_file_exists(result.schematic_path));
  assert(fs_file_exists(result.board_path));
  assert(fs_file_exists(result.project_file_path));
  assert(fs_file_exists(result.manifest_path));
  char *project_text_check = NULL;
  size_t project_text_check_length = 0u;
  read_text(result.project_file_path, &project_text_check,
            &project_text_check_length);
  assert(project_text_check_length > 0u);
  assert(strstr(project_text_check,
                "\"filename\": \"CopperCompilerFixture.kicad_pro\"") != NULL);
  free(project_text_check);

  Arena parse_arena;
  arena_init(&parse_arena, 65536u);
  test_kicad9_schematic_serialization_contract(&parse_arena,
                                               result.schematic_path);
  SchematicIR schematic;
  SchematicDiag schematic_diag;
  assert(schematic_load_kicad(result.schematic_path, &parse_arena, &schematic,
                              &schematic_diag) == SCHEMATIC_OK);
  assert(schematic.symbol_count == 2u);
  assert(schematic.label_count == 4u);
  assert(schematic.no_connect_count == 0u);
  Board board;
  BoardDiag board_diag;
  assert(board_load_kicad(result.board_path, &parse_arena, &board,
                          &board_diag) == BOARD_OK);
  assert(board.footprint_count == 2u);
  assert(board.pad_count == 4u);
  assert(board.net_count == 3u); /* net zero plus two logical nets */
  assert(board.track_count == 0u);
  assert(board.via_count == 0u);
  char *board_text_check = NULL;
  size_t board_text_check_length = 0u;
  read_text(result.board_path, &board_text_check, &board_text_check_length);
  assert(board_text_check_length > 0u);
  assert(strstr(board_text_check,
                "(sheetfile \"CopperCompilerFixture.kicad_sch\")") != NULL);

  /* R4: generated artifacts must match their manifest. */
  CopperKicadManifestVerifyResult manifest_verify;

  assert(copper_kicad_compile_manifest_verify(&arena, result.manifest_path,
                                              &result, &manifest_verify) ==
         COPPER_KICAD_COMPILE_OK);

  assert(manifest_verify.passed);
  assert(manifest_verify.complete);
  assert(manifest_verify.checked_file_count == 4u);
  assert(manifest_verify.mismatched_file_count == 0u);
  assert(manifest_verify.mismatched_identity_count == 0u);

  /* Inject a post-generation board modification. */
  char *mutated_board = (char *)malloc(board_text_check_length + 2u);

  assert(mutated_board != NULL);

  memcpy(mutated_board, board_text_check, board_text_check_length);

  mutated_board[board_text_check_length] = ' ';
  mutated_board[board_text_check_length + 1u] = '\0';

  assert(fs_write_file_atomic_replace(result.board_path, mutated_board,
                                      board_text_check_length + 1u) == FS_OK);

  /* Integrity check must detect the changed PCB bytes. */
  assert(copper_kicad_compile_manifest_verify(&arena, result.manifest_path,
                                              &result, &manifest_verify) ==
         COPPER_KICAD_COMPILE_ERR_INTEGRITY);

  assert(!manifest_verify.passed);
  assert(manifest_verify.complete);
  assert(manifest_verify.mismatched_file_count == 1u);

  /* Restore the original bytes and require a clean verification. */
  assert(fs_write_file_atomic_replace(result.board_path, board_text_check,
                                      board_text_check_length) == FS_OK);

  assert(copper_kicad_compile_manifest_verify(&arena, result.manifest_path,
                                              &result, &manifest_verify) ==
         COPPER_KICAD_COMPILE_OK);

  assert(manifest_verify.passed);

  free(mutated_board);
  free(board_text_check);
  arena_destroy(&parse_arena);

  /* Deterministic bytes for identical intent and libraries, independent of
   * the destination directory. */
  char second_output[FS_PATH_MAX];
  assert(fs_path_join(second_output, sizeof(second_output), current,
                      "copper_native_compile_test_out_2") == FS_OK);
  (void)fs_remove_tree(second_output);
  assert(fs_create_directories(second_output) == FS_OK);
  options.output_parent = second_output;
  CopperKicadCompileResult second;
  assert(copper_kicad_design_compile(&arena, &options, &second) ==
         COPPER_KICAD_COMPILE_OK);
  char *first_sch = NULL, *second_sch = NULL, *first_pcb = NULL,
       *second_pcb = NULL;
  size_t first_sch_n = 0, second_sch_n = 0, first_pcb_n = 0, second_pcb_n = 0;
  read_text(result.schematic_path, &first_sch, &first_sch_n);
  read_text(second.schematic_path, &second_sch, &second_sch_n);
  read_text(result.board_path, &first_pcb, &first_pcb_n);
  read_text(second.board_path, &second_pcb, &second_pcb_n);
  assert(first_sch_n == second_sch_n &&
         memcmp(first_sch, second_sch, first_sch_n) == 0);
  assert(first_pcb_n == second_pcb_n &&
         memcmp(first_pcb, second_pcb, first_pcb_n) == 0);
  free(first_sch);
  free(second_sch);
  free(first_pcb);
  free(second_pcb);
  (void)fs_remove_tree(output_parent);
  (void)fs_remove_tree(second_output);
  arena_destroy(&arena);
}

static void test_native_c_compiler_no_connect_serialization(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  char current[FS_PATH_MAX], fixture[FS_PATH_MAX], output_parent[FS_PATH_MAX];
  char symbols[FS_PATH_MAX], footprints[FS_PATH_MAX];
  assert(fs_get_current_directory(current, sizeof(current)) == FS_OK);
  assert(fs_path_join(fixture, sizeof(fixture), COPPER_TEST_SOURCE_DIR,
                      "tests/fixture_design_intent_no_connect.json") == FS_OK);
  assert(fs_path_join(symbols, sizeof(symbols), COPPER_TEST_SOURCE_DIR,
                      "tests/fixtures/catalogue_resolution/kicad/symbols") == FS_OK);
  assert(fs_path_join(footprints, sizeof(footprints), COPPER_TEST_SOURCE_DIR,
                      "tests/fixtures/catalogue_resolution/kicad/footprints") == FS_OK);
  assert(fs_path_join(output_parent, sizeof(output_parent), current,
                      "copper_native_compile_no_connect_test") == FS_OK);
  (void)fs_remove_tree(output_parent);
  assert(fs_create_directories(output_parent) == FS_OK);

  CopperKicadCompileOptions options = {fixture, output_parent, symbols,
                                        footprints, 0u};
  CopperKicadCompileResult result;
  assert(copper_kicad_design_compile(&arena, &options, &result) ==
         COPPER_KICAD_COMPILE_OK);
  assert(result.component_count == 3u);
  assert(result.pad_count == 6u);
  assert(result.no_connect_count == 1u);

  char *schematic_text = NULL;
  size_t schematic_length = 0u;
  read_text(result.schematic_path, &schematic_text, &schematic_length);
  assert(schematic_length > 0u);
  Arena parse_arena;
  arena_init(&parse_arena, 65536u);
  IRError error = {0};
  IRNode *root = ir_parse(&parse_arena, schematic_text,
                          schematic_length, &error);
  assert(root != NULL);
  size_t serialized_no_connects = 0u;
  for (const IRNode *child = root->first_child; child; child = child->next) {
    if (!list_head_is(child, "no_connect"))
      continue;
    const IRNode *at = ir_list_find(child, "at");
    assert(at != NULL);
    assert(ir_list_length(at) == 3u); /* head + X + Y, no angle */
    ++serialized_no_connects;
  }
  assert(serialized_no_connects == 1u);

  SchematicIR schematic;
  SchematicDiag schematic_diag;
  assert(schematic_load_kicad(result.schematic_path, &parse_arena, &schematic,
                              &schematic_diag) == SCHEMATIC_OK);
  assert(schematic.no_connect_count == 1u);

  free(schematic_text);
  (void)fs_remove_tree(output_parent);
  arena_destroy(&parse_arena);
  arena_destroy(&arena);
}

static void test_native_c_asset_context_replaces_python_helper(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  char current[FS_PATH_MAX], prompt[FS_PATH_MAX], symbols[FS_PATH_MAX];
  char footprints[FS_PATH_MAX], output_dir[FS_PATH_MAX],
      output_path[FS_PATH_MAX];
  assert(fs_get_current_directory(current, sizeof(current)) == FS_OK);
  assert(
      fs_path_join(prompt, sizeof(prompt), COPPER_TEST_SOURCE_DIR,
                   "tests/fixtures/kicad_compiler/asset_context_prompt.txt") ==
      FS_OK);
  assert(fs_path_join(symbols, sizeof(symbols), COPPER_TEST_SOURCE_DIR,
                      "tests/fixtures/catalogue_resolution/kicad/symbols") ==
         FS_OK);
  assert(fs_path_join(footprints, sizeof(footprints), COPPER_TEST_SOURCE_DIR,
                      "tests/fixtures/catalogue_resolution/kicad/footprints") ==
         FS_OK);
  assert(fs_path_join(output_dir, sizeof(output_dir), current,
                      "copper_native_asset_context_test") == FS_OK);
  (void)fs_remove_tree(output_dir);
  assert(fs_create_directories(output_dir) == FS_OK);
  assert(fs_path_join(output_path, sizeof(output_path), output_dir,
                      "context.json") == FS_OK);
  CopperKicadAssetContextResult result;
  assert(copper_kicad_asset_context_write(&arena, prompt, symbols, footprints,
                                          output_path,
                                          &result) == COPPER_KICAD_COMPILE_OK);
  assert(result.symbol_count == 1u);
  assert(result.footprint_count == 1u);
  assert(result.symbol_pin_count == 2u);
  assert(result.footprint_pad_count == 2u);
  char *json = NULL;
  size_t json_length = 0;
  read_text(output_path, &json, &json_length);
  assert(json_length > 0u);
  assert(strstr(json, "\"schema_version\": 2") != NULL);
  assert(strstr(json, "\"id\": \"Device:R\"") != NULL);
  assert(strstr(json, "\"electrical_type\": \"passive\"") != NULL);
  assert(strstr(json, "\"position_nm\"") != NULL);
  assert(strstr(json, "Device:R.") == NULL);
  free(json);
  (void)fs_remove_tree(output_dir);
  arena_destroy(&arena);
}

static void test_native_c_compiler_rejects_incomplete_pin_pad_mapping(void) {
  Arena arena;
  arena_init(&arena, 65536u);
  char current[FS_PATH_MAX], input[FS_PATH_MAX], symbols[FS_PATH_MAX],
      footprints[FS_PATH_MAX];
  char output[FS_PATH_MAX];
  assert(fs_get_current_directory(current, sizeof(current)) == FS_OK);
  assert(fs_path_join(
             input, sizeof(input), COPPER_TEST_SOURCE_DIR,
             "tests/fixtures/kicad_compiler/incomplete_mapping.json") == FS_OK);
  assert(fs_path_join(symbols, sizeof(symbols), COPPER_TEST_SOURCE_DIR,
                      "tests/fixtures/catalogue_resolution/kicad/symbols") ==
         FS_OK);
  assert(fs_path_join(footprints, sizeof(footprints), COPPER_TEST_SOURCE_DIR,
                      "tests/fixtures/catalogue_resolution/kicad/footprints") ==
         FS_OK);
  assert(fs_path_join(output, sizeof(output), current,
                      "copper_native_compile_bad_mapping") == FS_OK);
  (void)fs_remove_tree(output);
  CopperKicadCompileOptions options = {input, output, symbols, footprints, 0u};
  CopperKicadCompileResult result;
  CopperKicadCompileStatus status =
      copper_kicad_design_compile(&arena, &options, &result);
  assert(status == COPPER_KICAD_COMPILE_ERR_MAPPING ||
         status == COPPER_KICAD_COMPILE_ERR_SCHEMA);
  assert(!fs_directory_exists(output));
  arena_destroy(&arena);
}

int main(void) {
  test_native_c_compiler_round_trip();
  test_native_c_compiler_no_connect_serialization();
  test_native_c_asset_context_replaces_python_helper();
  test_native_c_compiler_rejects_incomplete_pin_pad_mapping();
  puts("Copper native KiCad design compiler tests passed.");
  return 0;
}
