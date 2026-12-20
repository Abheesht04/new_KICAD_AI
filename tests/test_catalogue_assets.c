#ifdef NDEBUG
#undef NDEBUG
#endif
#include "design_resolution_json.h"
#include "design_resolver.h"
#include "kicad_asset_resolver.h"
#include "kicad_catalogue_extract.h"
#include "filesystem.h"
#include "part_catalogue.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool has_text(const char *text, const char *needle) {
    return text && needle && strstr(text, needle) != NULL;
}


static void test_R2_01_catalogue_v1_backward_compatibility(void) {
    static const char text[] =
        "(copper_parts (schema 1)"
        " (part (id legacy_part) (kind R)"
        "  (pins (pin terminal 1 1))))";
    Arena arena;
    PartCatalogue catalogue;
    PartCatalogueError error;
    arena_init(&arena, 8192u);
    assert(part_catalogue_parse(&arena, text, sizeof(text) - 1u,
                                &catalogue, &error) == PART_CATALOGUE_OK);
    assert(catalogue.schema_version == 1u);
    assert(catalogue.part_count == 1u);
    assert(catalogue.parts[0].pin_count == 1u);
    assert(!catalogue.parts[0].pins[0].has_symbol_unit);
    assert(!catalogue.parts[0].pins[0].has_body_style);
    assert(catalogue.parts[0].pin_spec_count == 0u);
    assert(catalogue.parts[0].companion_metadata_status ==
           PART_COMPANION_METADATA_UNKNOWN);
    arena_destroy(&arena);
}

static void test_R2_02_catalogue_v2_pin_specs_and_provenance(void) {
    static const char text[] =
        "(copper_parts (schema 2)"
        " (part (id regulator_test) (kind IC)"
        "  (identity_source (url \"https://example.invalid/product-page\")"
        "   (document \"REG5V Product Page\") (status verified)"
        "   (verified_by \"test_reviewer\") (verified_on \"2026-11-21\"))"
        "  (pins (pin VIN 1 1 (unit 1) (body_style 1)))"
        "  (pin_specs"
        "   (pin_spec (unit 1) (body_style 1) (symbol_pin 1) (role power_in)"
        "    (operating_min_uv 4500000) (operating_max_uv 12000000)"
        "    (absolute_min_uv -300000) (absolute_max_uv 14000000)"
        "    (max_current_ua 1500000)"
        "    (source (url \"https://example.invalid/regulator.pdf\")"
        "            (document \"REG5V Datasheet\") (revision \"Rev A\")"
        "            (page 8) (status verified)"
        "            (verified_by \"test_reviewer\")"
        "            (verified_on \"2026-11-21\"))))"
        "  (companion_metadata complete_verified)))";
    Arena arena;
    PartCatalogue catalogue;
    PartCatalogueError error;
    arena_init(&arena, 16384u);
    PartCatalogueStatus status = part_catalogue_parse(
        &arena, text, sizeof(text) - 1u, &catalogue, &error);
    if (status != PART_CATALOGUE_OK)
        fprintf(stderr, "R2 V2 parse failed: %s field=%s message=%s\n",
                part_catalogue_status_name(status), error.field ? error.field : "-",
                error.message ? error.message : "-");
    assert(status == PART_CATALOGUE_OK);
    assert(catalogue.schema_version == 2u);
    assert(catalogue.part_count == 1u);
    const PartRecord *part = &catalogue.parts[0];
    assert(part->pin_count == 1u);
    assert(part->pins[0].has_symbol_unit && part->pins[0].symbol_unit == 1u);
    assert(part->pins[0].has_body_style && part->pins[0].body_style == 1u);
    assert(part->pin_spec_count == 1u);
    const PartPinElectricalSpec *spec =
        part_record_find_pin_spec(part, 1u, 1u, "1");
    assert(spec != NULL);
    assert(spec->role == PART_PIN_ROLE_POWER_IN);
    assert(spec->has_operating_min_uv && spec->operating_min_uv == 4500000);
    assert(spec->has_operating_max_uv && spec->operating_max_uv == 12000000);
    assert(spec->has_absolute_min_uv && spec->absolute_min_uv == -300000);
    assert(spec->has_absolute_max_uv && spec->absolute_max_uv == 14000000);
    assert(spec->has_max_current_ua && spec->max_current_ua == 1500000);
    assert(spec->source.status == PART_SOURCE_VERIFIED);
    assert(spec->source.page == 8u);
    assert(strcmp(spec->source.verified_by, "test_reviewer") == 0);
    assert(strcmp(part_pin_role_name(spec->role), "power_in") == 0);
    assert(part_record_pin_specs_verified(part));
    assert(part_record_sources_verified(part));
    assert(part->companion_metadata_status ==
           PART_COMPANION_METADATA_COMPLETE_VERIFIED);
    /* A verified identity cannot conceal an unverified pin-specific record. */
    ((PartPinElectricalSpec *)spec)->source.status = PART_SOURCE_UNVERIFIED;
    assert(!part_record_pin_specs_verified(part));
    assert(!part_record_sources_verified(part));
    arena_destroy(&arena);
}


static void test_R2_02_pin_electrical_invalid_ranges_rejected(void) {
    static const char text[] =
        "(copper_parts (schema 2)"
        " (part (id invalid_pin_range)"
        "  (pin_specs"
        "   (pin_spec (unit 1) (body_style 1) (symbol_pin 1) (role input)"
        "    (operating_min_uv 5000000) (operating_max_uv 3000000)"
        "    (source (url \"https://example.invalid/pin.pdf\")"
        "            (document \"Invalid test record\") (status unverified))))))";
    Arena arena;
    PartCatalogue catalogue;
    PartCatalogueError error;
    arena_init(&arena, 8192u);
    PartCatalogueStatus status = part_catalogue_parse(
        &arena, text, sizeof(text) - 1u, &catalogue, &error);
    assert(status == PART_CATALOGUE_ERR_RANGE);
    arena_destroy(&arena);
}

static void test_R2_03_symbol_inheritance_effective_pins(void) {
    static const char text[] =
        "(kicad_symbol_lib (version 20231120) (generator test)"
        " (symbol Base"
        "  (symbol Base_1_1"
        "   (pin input line (at 0 0 0) (length 1)"
        "    (name IN (effects (font (size 1 1))))"
        "    (number 1 (effects (font (size 1 1)))))"
        "   (pin passive line (at 0 1 0) (length 1)"
        "    (name GND (effects (font (size 1 1))))"
        "    (number 2 (effects (font (size 1 1)))))))"
        " (symbol Derived (extends Base)"
        "  (symbol Derived_1_1"
        "   (pin output line (at 0 1 0) (length 1)"
        "    (name OUT (effects (font (size 1 1))))"
        "    (number 2 (effects (font (size 1 1)))))"
        "   (pin output line (at 0 2 0) (length 1)"
        "    (name Y (effects (font (size 1 1))))"
        "    (number 3 (effects (font (size 1 1))))))))";
    Arena arena;
    KicadSymbolLibrary library;
    KicadAssetError error;
    KicadSymbolPin *pins = NULL;
    size_t pin_count = 0u;
    arena_init(&arena, 16384u);
    KicadAssetStatus status = kicad_symbol_library_parse(
        &arena, text, sizeof(text) - 1u, &library, &error);
    if (status != KICAD_ASSET_OK)
        fprintf(stderr, "R2 inherited-symbol parse failed: %s\n",
                error.message ? error.message : "-");
    assert(status == KICAD_ASSET_OK);
    const KicadSymbolAsset *derived = kicad_symbol_find(&library, "Derived");
    assert(derived != NULL && derived->pins_inherited);
    assert(kicad_symbol_effective_pins(&arena, &library, derived,
                                       &pins, &pin_count, &error) == KICAD_ASSET_OK);
    assert(pin_count == 3u);
    bool saw_parent_pin = false, saw_overridden_pin = false, saw_child_pin = false;
    for (size_t i = 0; i < pin_count; ++i) {
        if (strcmp(pins[i].number, "1") == 0 &&
            strcmp(pins[i].name, "IN") == 0 &&
            strcmp(pins[i].electrical_type, "input") == 0)
            saw_parent_pin = true;
        if (strcmp(pins[i].number, "2") == 0 &&
            strcmp(pins[i].name, "OUT") == 0 &&
            strcmp(pins[i].electrical_type, "output") == 0)
            saw_overridden_pin = true;
        if (strcmp(pins[i].number, "3") == 0 &&
            strcmp(pins[i].name, "Y") == 0)
            saw_child_pin = true;
    }
    assert(saw_parent_pin && saw_overridden_pin && saw_child_pin);
    arena_destroy(&arena);
}

static void test_R2_03_duplicate_top_level_symbol_names_rejected(void) {
    static const char text[] =
        "(kicad_symbol_lib (version 20231120) (generator test)"
        " (symbol R (symbol R_1_1"
        "  (pin passive line (at 0 0 0) (length 1)"
        "   (name A (effects (font (size 1 1))))"
        "   (number 1 (effects (font (size 1 1)))))))"
        " (symbol R (symbol R_1_1"
        "  (pin passive line (at 0 0 0) (length 1)"
        "   (name B (effects (font (size 1 1))))"
        "   (number 1 (effects (font (size 1 1))))))))";
    Arena arena;
    KicadSymbolLibrary library;
    KicadAssetError error;
    arena_init(&arena, 16384u);
    assert(kicad_symbol_library_parse(&arena, text, sizeof(text) - 1u,
                                      &library, &error) ==
           KICAD_ASSET_ERR_DUPLICATE);
    assert(error.message && strstr(error.message, "duplicate top-level symbol") != NULL);
    arena_destroy(&arena);
}

static void test_R2_04_multi_unit_mapping_requires_selectors(void) {
    static const char symbol_text[] =
        "(kicad_symbol_lib (version 20231120) (generator test)"
        " (symbol Dual"
        "  (symbol Dual_1_1"
        "   (pin input line (at 0 0 0) (length 1)"
        "    (name A (effects (font (size 1 1))))"
        "    (number 1 (effects (font (size 1 1))))))"
        "  (symbol Dual_2_1"
        "   (pin output line (at 0 1 0) (length 1)"
        "    (name B (effects (font (size 1 1))))"
        "    (number 1 (effects (font (size 1 1))))))))";
    static const char footprint_text[] =
        "(footprint DualPackage (version 20240108) (generator pcbnew)"
        " (layer F.Cu)"
        " (pad 1 smd rect (at 0 0) (size 1 1)"
        "  (layers F.Cu F.Paste F.Mask)))";
    static const char catalogue_text[] =
        "(copper_parts (schema 2)"
        " (part (id dual_test) (kind IC)"
        "  (symbol Test:Dual) (footprint Test:DualPackage)"
        "  (pins (pin signal 1 1))))";
    Arena arena;
    KicadSymbolLibrary library;
    KicadFootprintAsset footprint;
    PartCatalogue catalogue;
    PartCatalogueError parse_error;
    KicadAssetError asset_error;
    arena_init(&arena, 16384u);
    assert(kicad_symbol_library_parse(&arena, symbol_text,
        sizeof(symbol_text) - 1u, &library, &asset_error) == KICAD_ASSET_OK);
    assert(kicad_footprint_parse(&arena, footprint_text,
        sizeof(footprint_text) - 1u, &footprint, &asset_error) == KICAD_ASSET_OK);
    assert(footprint.pad_count == 1u);
    assert(strcmp(footprint.pads[0].layers, "F.Cu F.Paste F.Mask") == 0);
    assert(part_catalogue_parse(&arena, catalogue_text,
        sizeof(catalogue_text) - 1u, &catalogue, &parse_error) == PART_CATALOGUE_OK);
    PartRecord *part = &catalogue.parts[0];
    assert(kicad_part_assets_validate(part, &library, &footprint,
        &asset_error) == KICAD_ASSET_ERR_AMBIGUOUS);
    part->pins[0].has_symbol_unit = true;
    part->pins[0].symbol_unit = 1u;
    part->pins[0].has_body_style = true;
    part->pins[0].body_style = 1u;
    assert(kicad_part_assets_validate(part, &library, &footprint,
        &asset_error) == KICAD_ASSET_OK);
    PartPinElectricalSpec orphan_spec;
    memset(&orphan_spec, 0, sizeof(orphan_spec));
    orphan_spec.symbol_pin = "2";
    orphan_spec.symbol_unit = 1u;
    orphan_spec.body_style = 1u;
    orphan_spec.role = PART_PIN_ROLE_INPUT;
    part->pin_specs = &orphan_spec;
    part->pin_spec_count = 1u;
    assert(kicad_part_assets_validate(part, &library, &footprint,
        &asset_error) == KICAD_ASSET_ERR_NOT_FOUND);
    arena_destroy(&arena);
}

static void test_kicad_asset_resolution_and_design_json(void) {
    Arena arena;
    PartCatalogue catalogue;
    PartCatalogueError parse_error;
    DesignCatalogueView view;
    DesignPartQuery query;
    DesignResolveResult result;
    KicadAssetRootOptions root_options;
    KicadAssetRoots roots;
    KicadPartAssetResolution assets;
    KicadAssetError asset_error;
    DesignResolutionJsonInput json_input;
    const char *fixture = COPPER_TEST_SOURCE_DIR "/tests/fixtures/catalogue_resolution";
    char path[4096];
    char symbol_root[4096];
    char footprint_root[4096];
    char project_root[4096];
    size_t json_length = 0;
    char *json;

    arena_init(&arena, 32768u);
    (void)snprintf(path, sizeof(path), "%s/parts.sx", fixture);
    PartCatalogueStatus parse_status = part_catalogue_parse_file(&arena, path, &catalogue, &parse_error);
    if (parse_status != PART_CATALOGUE_OK) fprintf(stderr, "catalogue parse failed: %s field=%s message=%s item=%zu\n", part_catalogue_status_name(parse_status), parse_error.field ? parse_error.field : "-", parse_error.message ? parse_error.message : "-", parse_error.item_index);
    assert(parse_status == PART_CATALOGUE_OK);
    assert(catalogue.part_count == 3u);
    assert(catalogue.schema_version == 1u);
    assert(catalogue.parts[0].pin_count == 2u);
    assert(!catalogue.parts[0].pins[0].has_symbol_unit);
    assert(!catalogue.parts[0].pins[0].has_body_style);

    memset(&view, 0, sizeof(view));
    view.catalogue = &catalogue;
    view.source = DESIGN_CATALOGUE_USER;
    view.name = "fixture-user-catalogue";
    view.priority = design_catalogue_default_priority(DESIGN_CATALOGUE_USER);

    memset(&query, 0, sizeof(query));
    query.part_id = "resistor_test_10k";
    assert(design_resolve_part(&arena, &view, 1u, &query, &result) == DESIGN_RESOLVE_OK);
    assert(result.best && strcmp(result.best->part->id, "resistor_test_10k") == 0);

    memset(&root_options, 0, sizeof(root_options));
    (void)snprintf(symbol_root, sizeof(symbol_root), "%s/kicad/symbols", fixture);
    root_options.symbol_root = symbol_root;
    (void)snprintf(footprint_root, sizeof(footprint_root), "%s/kicad/footprints", fixture);
    root_options.footprint_root = footprint_root;
    assert(kicad_asset_roots_discover(&arena, &root_options, &roots) == KICAD_DISCOVERY_OK);
    assert(roots.symbols_available && roots.footprints_available);

    KicadAssetStatus asset_status = kicad_part_asset_resolve(&arena, result.best->part, &roots, &assets, &asset_error);
    if (asset_status != KICAD_ASSET_OK) fprintf(stderr, "asset resolve failed: %s: %s symbol=%s footprint=%s mapping=%s\n", kicad_asset_status_name(asset_status), asset_error.message ? asset_error.message : "-", kicad_asset_status_name(assets.symbol_status), kicad_asset_status_name(assets.footprint_status), kicad_asset_status_name(assets.mapping_status));
    assert(asset_status == KICAD_ASSET_OK);
    assert(assets.symbol_found && assets.footprint_found);
    assert(assets.explicit_mapping_valid);
    assert(assets.pin_map_resolution == KICAD_PIN_MAP_EXPLICIT_VALID);
    assert(assets.symbol && assets.symbol->pin_count == 2u);
    assert(assets.symbol->footprint_default &&
           strcmp(assets.symbol->footprint_default, "") == 0);
    assert(assets.symbol->footprint_filter && strcmp(assets.symbol->footprint_filter, "R_*") == 0);
    assert(assets.footprint && assets.footprint->pad_count == 2u);
    assert(assets.unique_symbol_pin_count == 2u);
    assert(assets.matching_pad_count == 2u);
    assert(assets.missing_pad_count == 0u);
    assert(assets.suggested_footprint_id == NULL);

    /* Different schematic pins must never alias one physical package pad. */
    PartRecord invalid_mapping = *result.best->part;
    PartPinMap invalid_pins[2] = {result.best->part->pins[0],
                                  result.best->part->pins[1]};
    invalid_mapping.pins = invalid_pins;
    invalid_pins[1].footprint_pad = invalid_pins[0].footprint_pad;
    assert(kicad_part_assets_validate(&invalid_mapping, assets.symbol_library,
                                      assets.footprint, &asset_error) ==
           KICAD_ASSET_ERR_DUPLICATE);

    /* A repeated logical terminal is also ambiguous even with distinct pads. */
    invalid_pins[1] = result.best->part->pins[1];
    invalid_pins[1].terminal = invalid_pins[0].terminal;
    assert(kicad_part_assets_validate(&invalid_mapping, assets.symbol_library,
                                      assets.footprint, &asset_error) ==
           KICAD_ASSET_ERR_DUPLICATE);

    /* Reusing one symbol pin identity is a duplicate mapping, not a second pin. */
    invalid_pins[1] = result.best->part->pins[1];
    invalid_pins[1].symbol_pin = invalid_pins[0].symbol_pin;
    assert(kicad_part_assets_validate(&invalid_mapping, assets.symbol_library,
                                      assets.footprint, &asset_error) ==
           KICAD_ASSET_ERR_DUPLICATE);

    memset(&json_input, 0, sizeof(json_input));
    json_input.catalogue_path = "parts.sx";
    json_input.query_kind = "R";
    json_input.resolution = &result;
    json_input.asset_roots = &roots;
    json_input.assets = &assets;
    json = design_resolution_json_to_string(&json_input, &json_length);
    assert(json && json_length > 0u);
    assert(has_text(json, "copper.design"));
    assert(has_text(json, "PART_ASSETS_RESOLVED"));
    assert(has_text(json, "EXPLICIT_VALID"));
    assert(has_text(json, "CTR-10K-0603"));
    assert(has_text(json, "R_0603_1608Metric"));
    assert(has_text(json, "pin_inventory_complete"));
    assert(has_text(json, "symbol_unit"));
    assert(has_text(json, "missing_fields"));
    free(json);

    /* No explicit mapping: exact pin/pad number equality is only an inference. */
    query.part_id = "resistor_inferred_10k";
    assert(design_resolve_part(&arena, &view, 1u, &query, &result) == DESIGN_RESOLVE_OK);
    assert(kicad_part_asset_resolve(&arena, result.best->part, &roots,
                                    &assets, &asset_error) == KICAD_ASSET_ERR_SCHEMA);
    assert(assets.inferred_mapping_possible);
    assert(!assets.explicit_mapping_valid);
    assert(assets.pin_map_resolution == KICAD_PIN_MAP_INFERRED_UNVERIFIED);

    /* Missing symbol/footprint metadata stays missing; KiCad can only suggest. */
    query.part_id = "resistor_sparse_10k";
    assert(design_resolve_part(&arena, &view, 1u, &query, &result) == DESIGN_RESOLVE_OK);
    assert(kicad_part_asset_resolve(&arena, result.best->part, &roots,
                                    &assets, &asset_error) != KICAD_ASSET_OK);
    assert(assets.suggested_symbol_id && strcmp(assets.suggested_symbol_id, "Device:R") == 0);
    assert(assets.symbol_found && assets.symbol_is_suggestion);
    assert(assets.suggested_footprint_filter != NULL);
    /* KiCad's stock Device:R deliberately leaves Footprint blank. A wildcard
       filter is a search hint, not permission to silently pick a package. */
    assert(assets.suggested_footprint_id == NULL);
    assert(!assets.footprint_found && !assets.footprint_is_suggestion);
    assert(!assets.explicit_mapping_valid);
    assert(assets.pin_map_resolution == KICAD_PIN_MAP_NOT_CHECKED);

    /* JSON must make incomplete/suggested assets visible rather than imply readiness. */
    memset(&json_input, 0, sizeof(json_input));
    json_input.catalogue_path = "parts.sx";
    json_input.query_kind = "R";
    json_input.resolution = &result;
    json_input.asset_roots = &roots;
    json_input.assets = &assets;
    json = design_resolution_json_to_string(&json_input, &json_length);
    assert(json && json_length > 0u);
    assert(has_text(json, "ASSET_RESOLUTION_INCOMPLETE"));
    assert(has_text(json, "SUGGESTION_RESOLVED"));
    assert(has_text(json, "pin_map_verified\":false"));
    free(json);

    /* Project-local library tables take precedence and expand KIPRJMOD. */
    query.part_id = "resistor_test_10k";
    assert(design_resolve_part(&arena, &view, 1u, &query, &result) == DESIGN_RESOLVE_OK);
    memset(&root_options, 0, sizeof(root_options));
    (void)snprintf(project_root, sizeof(project_root), "%s/project", fixture);
    root_options.project_directory = project_root;
    assert(kicad_asset_roots_discover(&arena, &root_options, &roots) == KICAD_DISCOVERY_OK);
    assert(roots.symbol_table_path && roots.footprint_table_path);
    assert(kicad_part_asset_resolve(&arena, result.best->part, &roots,
                                    &assets, &asset_error) == KICAD_ASSET_OK);
    assert(assets.symbol_found && assets.footprint_found && assets.explicit_mapping_valid);
    assert(has_text(assets.symbol_path, "local_symbols"));
    assert(has_text(assets.footprint_path, "local_footprints"));
    arena_destroy(&arena);
}


static void test_R2_04_json_pin_specs_and_kicad_evidence_export(void) {
    static const char json[] =
        "{\"schema\":\"copper.parts-json\",\"schema_version\":1,\"parts\":["
        "{\"id\":\"resistor_json_test\",\"kind\":\"R\",\"symbol\":\"Device:R\","
        "\"footprint\":\"Resistor_SMD:R_0603_1608Metric\",\"pins\":["
        "{\"terminal\":\"1\",\"symbol_pin\":\"1\",\"footprint_pad\":\"1\"},"
        "{\"terminal\":\"2\",\"symbol_pin\":\"2\",\"footprint_pad\":\"2\"}],"
        "\"pin_specs\":[{\"unit\":1,\"body_style\":1,\"symbol_pin\":\"1\",\"role\":\"passive\","
        "\"source\":{\"url\":\"kicad-library://pin\",\"document\":\"Device.kicad_sym\",\"status\":\"unverified\"}}]}]}";
    Arena arena;
    PartCatalogue catalogue;
    PartCatalogueError error;
    arena_init(&arena, 16384u);
    PartCatalogueStatus status = part_catalogue_parse(
        &arena, json, sizeof(json) - 1u, &catalogue, &error);
    if (status != PART_CATALOGUE_OK)
        fprintf(stderr, "JSON pin-spec parse failed: %s field=%s message=%s\n",
                part_catalogue_status_name(status), error.field ? error.field : "-",
                error.message ? error.message : "-");
    assert(status == PART_CATALOGUE_OK);
    assert(catalogue.part_count == 1u);
    assert(catalogue.parts[0].pin_count == 2u);
    assert(catalogue.parts[0].pin_spec_count == 1u);
    assert(catalogue.parts[0].pin_specs[0].role == PART_PIN_ROLE_PASSIVE);
    assert(catalogue.parts[0].pin_specs[0].source.status == PART_SOURCE_UNVERIFIED);
    arena_destroy(&arena);
}


static void test_kicad_catalogue_extract_report(void) {
    const char *fixture = COPPER_TEST_SOURCE_DIR "/tests/fixtures/catalogue_resolution";
    char catalogue_path[4096], symbols_root[4096], footprints_root[4096];
    const char *output_path = "kicad_catalogue_extract_test.json";
    KicadCatalogueExtractSummary summary = {0};
    KicadAssetError error = {0};
    (void)snprintf(catalogue_path, sizeof(catalogue_path), "%s/parts.sx", fixture);
    (void)snprintf(symbols_root, sizeof(symbols_root), "%s/kicad/symbols", fixture);
    (void)snprintf(footprints_root, sizeof(footprints_root), "%s/kicad/footprints", fixture);
    KicadAssetStatus status = kicad_catalogue_extract_write(
        catalogue_path, symbols_root, footprints_root, output_path,
        &summary, &error);
    if (status != KICAD_ASSET_OK)
        fprintf(stderr, "KiCad catalogue extraction failed: %s\n",
                error.message ? error.message : "-");
    assert(status == KICAD_ASSET_OK);
    assert(summary.part_count == 3u);
    assert(summary.symbol_resolved_count == 2u);
    assert(summary.footprint_resolved_count == 2u);
    assert(summary.exact_mapping_candidate_count == 1u);
    assert(summary.explicit_mapping_valid_count == 1u);
    Arena report_arena;
    const unsigned char *report_data = NULL;
    size_t report_size = 0u;
    arena_init(&report_arena, 8192u);
    assert(fs_read_file_arena(&report_arena, output_path, &report_data,
                              &report_size) == FS_OK);
    assert(report_size > 0u);
    const char *buffer = (const char *)report_data;
    assert(strstr(buffer, "copper.kicad-catalogue-evidence") != NULL);
    assert(strstr(buffer, "symbol_pins") != NULL);
    assert(strstr(buffer, "footprint_pads") != NULL);
    assert(strstr(buffer, "proposed_pin_specs") != NULL);
    assert(strstr(buffer, "symbol_metadata") != NULL);
    assert(strstr(buffer, "simulation") != NULL);
    assert(strstr(buffer, "footprint_metadata") != NULL);
    assert(strstr(buffer, "exact_number_mapping_candidate") != NULL);
    arena_destroy(&report_arena);
    remove(output_path);
}


static void test_kicad_symbol_simulation_properties_are_extracted_as_evidence(void) {
    static const char symbol_text[] =
        "(kicad_symbol_lib (version 20231120) (generator test)"
        " (symbol TestPart"
        "  (property \"Reference\" \"U\" (at 0 0 0) (effects (font (size 1 1))))"
        "  (property \"Sim.Name\" \"test_model\" (at 0 0 0) (effects (font (size 1 1))))"
        "  (property \"Sim.Library\" \"test.lib\" (at 0 0 0) (effects (font (size 1 1))))"
        "  (symbol TestPart_1_1"
        "   (pin passive line (at 0 0 0) (length 1)"
        "    (name P (effects (font (size 1 1))))"
        "    (number 1 (effects (font (size 1 1))))))))";
    Arena arena;
    KicadSymbolLibrary library;
    KicadAssetError error = {0};
    arena_init(&arena, 8192u);
    assert(kicad_symbol_library_parse(&arena, symbol_text,
        sizeof(symbol_text) - 1u, &library, &error) == KICAD_ASSET_OK);
    const KicadSymbolAsset *symbol = kicad_symbol_find(&library, "TestPart");
    assert(symbol != NULL);
    assert(symbol->sim_name && strcmp(symbol->sim_name, "test_model") == 0);
    assert(symbol->sim_library && strcmp(symbol->sim_library, "test.lib") == 0);
    arena_destroy(&arena);
}

int main(void) {
    test_R2_01_catalogue_v1_backward_compatibility();
    test_R2_02_catalogue_v2_pin_specs_and_provenance();
    test_R2_02_pin_electrical_invalid_ranges_rejected();
    test_R2_03_symbol_inheritance_effective_pins();
    test_R2_03_duplicate_top_level_symbol_names_rejected();
    test_R2_04_multi_unit_mapping_requires_selectors();
    test_kicad_asset_resolution_and_design_json();
    puts("Catalogue asset resolution tests passed.");
    test_R2_04_json_pin_specs_and_kicad_evidence_export();
    test_kicad_catalogue_extract_report();
    test_kicad_symbol_simulation_properties_are_extracted_as_evidence();
    return 0;
}
