#ifdef NDEBUG
#undef NDEBUG
#endif
#include "json_extractor.h"
#include "design_intent.h"
#include "intent_resolver.h"
#include "part_catalogue.h"
#include "fab_rules.h"
#include "kicad_asset_resolver.h"
#include "filesystem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_json_extractor(void) {
    static const char json[] = "{\"name\":\"R\\u0031\\n\",\"items\":[1,2.5,true,null],\"escaped\\u006bey\":\"ok\"}";
    Arena arena; CopperJsonDocument doc; CopperJsonError error;
    arena_init(&arena, 4096u);
    assert(copper_json_parse(&arena, json, sizeof(json) - 1u, &doc, &error) == COPPER_JSON_OK);
    size_t name = copper_json_object_get(&doc, doc.root, "name");
    const char *decoded = NULL;
    assert(copper_json_token_string(&doc, name, &arena, &decoded));
    assert(strcmp(decoded, "R1\n") == 0);
    size_t items = copper_json_object_get(&doc, doc.root, "items");
    assert(doc.tokens[items].child_count == 4u);
    int64_t scaled = 0;
    assert(copper_json_token_scaled_i64(&doc, copper_json_array_at(&doc, items, 1u), 1000, &scaled));
    assert(scaled == 2500);
    assert(copper_json_object_get(&doc, doc.root, "escapedkey") != COPPER_JSON_NO_TOKEN);
    arena_destroy(&arena);

    static const char duplicate[] = "{\"a\":1,\"\\u0061\":2}";
    arena_init(&arena, 1024u);
    assert(copper_json_parse(&arena, duplicate, sizeof(duplicate) - 1u, &doc, &error) == COPPER_JSON_ERR_DUPLICATE_KEY);
    arena_destroy(&arena);

    static const char invalid[] = "{\"x\":01}";
    arena_init(&arena, 1024u);
    assert(copper_json_parse(&arena, invalid, sizeof(invalid) - 1u, &doc, &error) == COPPER_JSON_ERR_SYNTAX);
    arena_destroy(&arena);

    /* Store malformed UTF-8 as octets. Converting 0xC0/0x80 integer
       constants directly to signed char triggers MSVC C4310. */
    static const unsigned char invalid_utf8[] = {0x22u, 0xc0u, 0x80u, 0x22u};
    arena_init(&arena, 1024u);
    assert(copper_json_parse(&arena, (const char *)invalid_utf8,
                             sizeof(invalid_utf8), &doc, &error) == COPPER_JSON_ERR_SYNTAX);
    arena_destroy(&arena);
}

static const char *divider_intent_json(void) {
    return "{"
        "\"schema\":\"copper.design-intent\","
        "\"schema_version\":1,"
        "\"design_id\":\"divider-demo\","
        "\"name\":\"Loaded divider\","
        "\"description\":\"Three volt output from five volt input\","
        "\"components\":["
          "{\"reference\":\"R1\",\"kind\":\"resistor\",\"value\":\"1k\",\"part_id\":\"resistor_test_10k\",\"rating_constraints\":[{\"name\":\"resistance\",\"bound\":\"nominal\",\"unit\":\"uohm\",\"minimum_value\":10000000000,\"maximum_value\":10000000000}]},"
          "{\"reference\":\"R2\",\"kind\":\"R\",\"value\":\"1.5k\",\"part_id\":\"resistor_test_10k\"}"
        "],"
        "\"nets\":[{\"name\":\"VIN\"},{\"name\":\"VOUT\"},{\"name\":\"GND\"}],"
        "\"connections\":["
          "{\"reference\":\"R1\",\"pin\":\"1\",\"net\":\"VIN\"},"
          "{\"reference\":\"R1\",\"pin\":\"2\",\"net\":\"VOUT\"},"
          "{\"reference\":\"R2\",\"pin\":\"1\",\"net\":\"VOUT\"},"
          "{\"reference\":\"R2\",\"pin\":\"2\",\"net\":\"GND\"}"
        "],"
        "\"requirements\":[{\"type\":\"dc_output_voltage\",\"net\":\"VOUT\",\"target\":3.0,\"unit\":\"V\",\"tolerance\":0.05}],"
        "\"dfm\":{\"layer_count\":2,\"soldermask_color\":\"green\",\"board_thickness_mm\":1.6}"
      "}";
}

static void load_default_fab_rules(Arena *arena, FabRuleSet *rules) {
    char path[4096];
    (void)snprintf(path, sizeof(path), "%s/jlcpcb_rules.rules", COPPER_TEST_SOURCE_DIR);
    assert(fab_rules_load(path, arena, "2026-11-19", 30u, rules) == FAB_OK);
}

static void test_unknown_intent_fields_rejected(void) {
    static const char *const bad_json[] = {
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,\"components\":[{\"reference\":\"R1\"}],\"future_field\":true}",
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,\"components\":[{\"reference\":\"R1\",\"invented_pin_magic\":\"x\"}]}",
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,\"components\":[{\"reference\":\"R1\"}],\"dfm\":{\"unknown_fab_rule\":0.1}}"
    };
    for (size_t i = 0; i < sizeof(bad_json) / sizeof(bad_json[0]); ++i) {
        Arena arena;
        CopperDesignIntent intent;
        CopperDesignIntentError error;
        arena_init(&arena, 4096u);
        CopperDesignIntentStatus status = copper_design_intent_parse(
            &arena, bad_json[i], strlen(bad_json[i]), &intent, &error);
        assert(status == COPPER_INTENT_ERR_SCHEMA);
        assert(error.message != NULL);
        assert(strstr(error.message, "not defined") != NULL);
        arena_destroy(&arena);
    }
}

static void test_intent_no_connect_declarations(void) {
    static const char valid[] =
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
        "\"components\":[{\"reference\":\"U1\"}],"
        "\"nets\":[{\"name\":\"VCC\"}],"
        "\"connections\":[{\"reference\":\"U1\",\"pin\":\"1\",\"net\":\"VCC\"}],"
        "\"no_connects\":[{\"reference\":\"U1\",\"pin\":\"2\"}]}";
    Arena arena;
    CopperDesignIntent intent;
    CopperDesignIntentError error;

    arena_init(&arena, 8192u);
    CopperDesignIntentStatus status = copper_design_intent_parse(
        &arena, valid, sizeof(valid) - 1u, &intent, &error);
    if (status != COPPER_INTENT_OK) {
        fprintf(stderr, "no-connect parse failed: %s field=%s message=%s\n",
                copper_design_intent_status_name(status),
                error.field ? error.field : "-",
                error.message ? error.message : "-");
    }
    assert(status == COPPER_INTENT_OK);
    assert(intent.no_connect_count == 1u);
    assert(strcmp(intent.no_connects[0].reference, "U1") == 0);
    assert(strcmp(intent.no_connects[0].pin, "2") == 0);
    assert(intent.connection_count == 1u);
    arena_destroy(&arena);

    static const char duplicate[] =
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
        "\"components\":[{\"reference\":\"U1\"}],"
        "\"no_connects\":[{\"reference\":\"U1\",\"pin\":\"2\"},"
        "{\"reference\":\"U1\",\"pin\":\"2\"}]}";
    arena_init(&arena, 8192u);
    status = copper_design_intent_parse(
        &arena, duplicate, sizeof(duplicate) - 1u, &intent, &error);
    assert(status == COPPER_INTENT_ERR_DUPLICATE);
    assert(error.field && strcmp(error.field, "no_connects.pin") == 0);
    assert(error.message && strstr(error.message, "only one") != NULL);
    arena_destroy(&arena);

    static const char conflict[] =
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
        "\"components\":[{\"reference\":\"U1\"}],"
        "\"nets\":[{\"name\":\"VCC\"}],"
        "\"connections\":[{\"reference\":\"U1\",\"pin\":\"2\",\"net\":\"VCC\"}],"
        "\"no_connects\":[{\"reference\":\"U1\",\"pin\":\"2\"}]}";
    arena_init(&arena, 8192u);
    status = copper_design_intent_parse(
        &arena, conflict, sizeof(conflict) - 1u, &intent, &error);
    assert(status == COPPER_INTENT_ERR_CONFLICT);
    assert(strcmp(copper_design_intent_status_name(status), "CONFLICT") == 0);
    assert(error.field && strcmp(error.field, "no_connects.pin") == 0);
    assert(error.message && strstr(error.message, "both connected") != NULL);
    arena_destroy(&arena);

    /* Error details are optional; status values must remain correct. */
    arena_init(&arena, 8192u);
    status = copper_design_intent_parse(
        &arena, conflict, sizeof(conflict) - 1u, &intent, NULL);
    assert(status == COPPER_INTENT_ERR_CONFLICT);
    arena_destroy(&arena);

    static const char wrong_type[] =
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
        "\"components\":[{\"reference\":\"U1\"}],\"no_connects\":{}}";
    arena_init(&arena, 4096u);
    status = copper_design_intent_parse(
        &arena, wrong_type, sizeof(wrong_type) - 1u, &intent, &error);
    assert(status == COPPER_INTENT_ERR_TYPE);
    assert(error.field && strcmp(error.field, "no_connects") == 0);
    arena_destroy(&arena);

    static const char unknown_field[] =
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
        "\"components\":[{\"reference\":\"U1\"}],"
        "\"no_connects\":[{\"reference\":\"U1\",\"pin\":\"2\",\"reason\":\"unused\"}]}";
    arena_init(&arena, 4096u);
    status = copper_design_intent_parse(
        &arena, unknown_field, sizeof(unknown_field) - 1u, &intent, &error);
    assert(status == COPPER_INTENT_ERR_SCHEMA);
    assert(error.field && strcmp(error.field, "no_connects") == 0);
    assert(error.message && strstr(error.message, "not defined") != NULL);
    arena_destroy(&arena);
}

static void test_intent_and_default_dfm(void) {
    Arena arena; CopperDesignIntent intent; CopperDesignIntentError error;
    arena_init(&arena, 8192u);
    const char *json = divider_intent_json();
    CopperDesignIntentStatus status = copper_design_intent_parse(
        &arena, json, strlen(json), &intent, &error);
    if (status != COPPER_INTENT_OK)
        fprintf(stderr, "intent parse failed: %s field=%s message=%s\n",
                copper_design_intent_status_name(status),
                error.field ? error.field : "-", error.message ? error.message : "-");
    assert(status == COPPER_INTENT_OK);
    assert(intent.component_count == 2u && intent.net_count == 3u);
    assert(intent.connection_count == 4u && intent.requirement_count == 1u);
    assert(strcmp(intent.requirements[0].target, "3.0") == 0);
    assert(intent.components[0].rating_constraint_count == 1u);
    assert(intent.components[0].rating_constraints[0].minimum_value == INT64_C(10000000000));
    assert(strcmp(intent.components[0].reference, "R1") == 0);
    assert(intent.dfm_was_supplied);
    assert(intent.dfm.profile_id == NULL); /* profile metadata comes from the selected .rules file */
    assert(intent.dfm.layer_count == 2u && intent.dfm.copper_oz_x10 == 0u);
    assert(intent.dfm.board_thickness_nm == 1600000);
    assert(intent.dfm.min_track_width_nm == 0);
    assert(intent.dfm.min_clearance_nm == 0);
    assert(intent.dfm.preferred_track_width_nm == 0);
    assert(intent.dfm.preferred_clearance_nm == 0);
    assert(intent.dfm.min_board_dimension_nm == 0);
    FabRuleSet rules;
    load_default_fab_rules(&arena, &rules);
    CopperDesignIntentStatus dfm_status = copper_design_intent_apply_fab_rules(&intent, &rules, &error);
    if (dfm_status != COPPER_INTENT_OK) fprintf(stderr, "fab apply failed: %s field=%s message=%s\n", copper_design_intent_status_name(dfm_status), error.field ? error.field : "-", error.message ? error.message : "-");
    assert(dfm_status == COPPER_INTENT_OK);
    assert(intent.dfm.fabrication_rules_applied);
    assert(intent.dfm.profile_capabilities_applicable);
    assert(intent.dfm.profile_id && strcmp(intent.dfm.profile_id, "jlcpcb.rigid.fr4") == 0);
    assert(intent.dfm.fabricator && strcmp(intent.dfm.fabricator, "JLCPCB") == 0);
    assert(intent.dfm.board_type && strcmp(intent.dfm.board_type, "rigid") == 0);
    assert(intent.dfm.material && strcmp(intent.dfm.material, "FR-4") == 0);
    assert(intent.dfm.layer_count == 2u && intent.dfm.copper_oz_x10 == 10u);
    assert(intent.dfm.board_thickness_nm == 1600000);
    assert(intent.dfm.preferred_track_width_nm == 200000);
    assert(intent.dfm.preferred_clearance_nm == 200000);
    assert(intent.dfm.preferred_via_diameter_nm == 600000);
    assert(intent.dfm.preferred_via_drill_nm == 300000);
    assert(intent.dfm.min_track_width_nm == 100000);
    assert(intent.dfm.min_clearance_nm == 100000);
    assert(intent.dfm.min_drill_nm == 150000);
    assert(intent.dfm.min_via_diameter_nm == 250000);
    assert(intent.dfm.min_via_drill_nm == 150000);
    assert(intent.dfm.min_pth_annular_ring_nm == 180000);
    assert(intent.dfm.min_via_annular_ring_nm == 50000);
    assert(intent.dfm.min_npth_drill_nm == 500000);
    assert(intent.dfm.recommended_npth_pad_ring_nm == 450000);
    assert(intent.dfm.min_silkscreen_to_pad_nm == 150000);
    assert(intent.dfm.min_copper_to_edge_nm == 200000);
    assert(intent.dfm.min_soldermask_bridge_nm == 100000);
    assert(intent.dfm.min_silkscreen_line_nm == 150000);
    assert(intent.dfm.min_silkscreen_text_height_nm == 1000000);
    assert(intent.dfm.min_board_dimension_nm == 3000000);
    assert(intent.dfm.min_board_thickness_nm == 400000);
    assert(intent.dfm.max_board_thickness_nm == 4500000);
    assert(intent.dfm.source_url && strstr(intent.dfm.source_url, "jlcpcb.com") != NULL);
    assert(intent.dfm.retrieved && strcmp(intent.dfm.retrieved, "2026-11-19") == 0);
    assert((intent.dfm.defaulted_fields & COPPER_DFM_DEFAULT_RULES) == 0u);
    assert(intent.dfm.source == COPPER_INTENT_DFM_MERGED_DEFAULTS);
    assert((intent.dfm.defaulted_fields & COPPER_DFM_DEFAULT_COPPER_WEIGHT) != 0u);
    assert((intent.dfm.defaulted_fields & COPPER_DFM_DEFAULT_THICKNESS) == 0u);
    arena_destroy(&arena);

    static const char no_dfm[] = "{\"schema\":\"copper.design-intent\",\"schema_version\":1,\"components\":[{\"reference\":\"R1\"}]}";
    arena_init(&arena, 4096u);
    assert(copper_design_intent_parse(&arena, no_dfm, sizeof(no_dfm) - 1u,
                                      &intent, &error) == COPPER_INTENT_OK);
    assert(!intent.dfm_was_supplied);
    assert(intent.dfm.source == COPPER_INTENT_DFM_DEFAULT_PROFILE);
    assert(intent.dfm.defaulted_fields != 0u);
    assert(intent.dfm.profile_id == NULL);
    assert(intent.dfm.source_url == NULL && intent.dfm.retrieved == NULL);
    FabRuleSet default_rules;
    load_default_fab_rules(&arena, &default_rules);
    assert(copper_design_intent_apply_fab_rules(&intent, &default_rules, &error) == COPPER_INTENT_OK);
    assert(intent.dfm.fabrication_rules_applied && intent.dfm.min_track_width_nm == 100000);
    assert(intent.dfm.source == COPPER_INTENT_DFM_DEFAULT_PROFILE);
    arena_destroy(&arena);

    static const char other_fab[] = "{\"schema\":\"copper.design-intent\",\"schema_version\":1,\"components\":[{\"reference\":\"R1\"}],\"dfm\":{\"fabricator\":\"PCBWay\"}}";
    arena_init(&arena, 4096u);
    assert(copper_design_intent_parse(&arena, other_fab, sizeof(other_fab) - 1u,
                                      &intent, &error) == COPPER_INTENT_OK);
    assert(!intent.dfm.profile_capabilities_applicable);
    FabRuleSet mismatched_rules;
    load_default_fab_rules(&arena, &mismatched_rules);
    assert(copper_design_intent_apply_fab_rules(&intent, &mismatched_rules, &error) == COPPER_INTENT_ERR_SCHEMA);
    assert(!intent.dfm.fabrication_rules_applied);
    assert(intent.dfm.profile_id == NULL);
    assert(intent.dfm.fabricator && strcmp(intent.dfm.fabricator, "PCBWay") == 0);
    arena_destroy(&arena);
}


static void test_dfm_defaults_cannot_relax_fabricator_limits(void) {
    static const char relaxed_minimum[] =
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
        "\"components\":[{\"reference\":\"R1\"}],"
        "\"dfm\":{\"min_track_width_mm\":0.05}}";
    static const char invalid_preference[] =
        "{\"schema\":\"copper.design-intent\",\"schema_version\":1,"
        "\"components\":[{\"reference\":\"R1\"}],"
        "\"dfm\":{\"preferred_track_width_mm\":0.05}}";
    Arena arena;
    CopperDesignIntent intent;
    CopperDesignIntentError error;
    FabRuleSet rules;

    arena_init(&arena, 8192u);
    assert(copper_design_intent_parse(&arena, relaxed_minimum,
        sizeof(relaxed_minimum) - 1u, &intent, &error) == COPPER_INTENT_OK);
    load_default_fab_rules(&arena, &rules);
    assert(copper_design_intent_apply_fab_rules(&intent, &rules, &error) == COPPER_INTENT_OK);
    assert(intent.dfm.min_track_width_nm == 100000);
    arena_destroy(&arena);

    arena_init(&arena, 8192u);
    assert(copper_design_intent_parse(&arena, invalid_preference,
        sizeof(invalid_preference) - 1u, &intent, &error) == COPPER_INTENT_OK);
    load_default_fab_rules(&arena, &rules);
    assert(copper_design_intent_apply_fab_rules(&intent, &rules, &error) == COPPER_INTENT_ERR_RANGE);
    assert(!intent.dfm.fabrication_rules_applied);
    assert(intent.dfm.preferred_track_width_nm == 50000); /* failed apply is transactional */
    arena_destroy(&arena);
}

static void test_sample_intent_file(void) {
    char path[4096];
    char json[16384];
    (void)snprintf(path, sizeof(path), "%s/examples/loaded_voltage_divider.intent.json",
                   COPPER_TEST_SOURCE_DIR);
    void *file_data = NULL;
    size_t length = 0u;
    assert(fs_read_file(path, &file_data, &length) == FS_OK);
    assert(file_data != NULL && length < sizeof(json));
    if (file_data == NULL || length >= sizeof(json)) {
        free(file_data);
        return;
    }
    memcpy(json, file_data, length);
    free(file_data);
    json[length] = '\0';

    Arena arena; CopperDesignIntent intent; CopperDesignIntentError error;
    FabRuleSet rules;
    arena_init(&arena, 32768u);
    assert(copper_design_intent_parse(&arena, json, length, &intent, &error) == COPPER_INTENT_OK);
    assert(intent.component_count == 2u && intent.connection_count == 4u);
    assert(intent.components[0].rating_constraint_count == 2u);
    load_default_fab_rules(&arena, &rules);
    assert(copper_design_intent_apply_fab_rules(&intent, &rules, &error) == COPPER_INTENT_OK);
    assert(intent.dfm.fabrication_rules_applied);
    assert(intent.dfm.source == COPPER_INTENT_DFM_MERGED_DEFAULTS);
    arena_destroy(&arena);
}

static bool resolution_has_issue(const CopperIntentResolution *resolution,
                                 CopperIntentResolveIssueCode code) {
    if (!resolution) return false;
    for (size_t i = 0; i < resolution->issue_count; ++i) {
        if (resolution->issues[i].code == code) return true;
    }
    return false;
}

static void test_intent_resolution(void) {
    Arena arena; PartCatalogue catalogue; PartCatalogueError parse_error;
    CopperDesignIntent intent; CopperDesignIntentError intent_error;
    DesignCatalogueView view; CopperIntentResolverOptions options;
    CopperIntentResolution result;
    FabRuleSet fab_rules;
    KicadAssetRootOptions root_options;
    KicadAssetRoots roots;
    char path[4096];
    char symbol_root[4096], footprint_root[4096];
    arena_init(&arena, 32768u);
    (void)snprintf(path, sizeof(path), "%s/tests/fixtures/catalogue_resolution/parts.sx", COPPER_TEST_SOURCE_DIR);
    assert(part_catalogue_parse_file(&arena, path, &catalogue, &parse_error) == PART_CATALOGUE_OK);
    const char *json = divider_intent_json();
    assert(copper_design_intent_parse(&arena, json, strlen(json), &intent, &intent_error) == COPPER_INTENT_OK);
    load_default_fab_rules(&arena, &fab_rules);
    assert(copper_design_intent_apply_fab_rules(&intent, &fab_rules, &intent_error) == COPPER_INTENT_OK);
    memset(&root_options, 0, sizeof(root_options));
    (void)snprintf(symbol_root, sizeof(symbol_root), "%s/tests/fixtures/catalogue_resolution/kicad/symbols", COPPER_TEST_SOURCE_DIR);
    (void)snprintf(footprint_root, sizeof(footprint_root), "%s/tests/fixtures/catalogue_resolution/kicad/footprints", COPPER_TEST_SOURCE_DIR);
    root_options.symbol_root = symbol_root;
    root_options.footprint_root = footprint_root;
    assert(kicad_asset_roots_discover(&arena, &root_options, &roots) == KICAD_DISCOVERY_OK);
    memset(&view, 0, sizeof(view));
    view.catalogue = &catalogue; view.source = DESIGN_CATALOGUE_USER;
    view.name = "test-catalogue"; view.priority = design_catalogue_default_priority(DESIGN_CATALOGUE_USER);
    memset(&options, 0, sizeof(options));
    options.catalogues = &view; options.catalogue_count = 1u;
    options.asset_roots = &roots; options.check_kicad_assets = true;
    CopperIntentResolveStatus status = copper_intent_resolve(&arena, &intent, &options, &result);
    assert(status == COPPER_INTENT_RESOLVE_OK);
    assert(result.all_parts_resolved && result.all_connections_resolved);
    assert(result.asset_check_requested);
    assert(result.all_assets_checked);
    assert(result.all_assets_resolved);
    assert(result.components[0].assets_checked && result.components[0].assets_resolved);
    assert(result.components[1].assets_checked && result.components[1].assets_resolved);
    assert(result.components[0].logical_pin_inventory_complete);
    assert(result.components[0].footprint_pad_mapping_complete);
    assert(result.dfm_rules_applied && result.dfm_profile_applicable);
    assert(result.usable_for_topology);
    assert(result.component_count == 2u);
    assert(result.components[0].selected &&
           strcmp(result.components[0].selected->part->id, "resistor_test_10k") == 0);
    assert(result.dfm_profile_assumed);

    /* A pin explicitly removed from the connection list and placed in
     * no_connects must resolve against the catalogue pin inventory. */
    CopperDesignIntent nc_intent = intent;
    CopperIntentNoConnect nc_decl[2] = {
        {"R2", "2"},
        {"R2", "2"}
    };
    nc_intent.connection_count = intent.connection_count - 1u;
    nc_intent.no_connects = nc_decl;
    nc_intent.no_connect_count = 1u;

    Arena nc_arena;
    CopperIntentResolution nc_result;
    arena_init(&nc_arena, 32768u);
    status = copper_intent_resolve(&nc_arena, &nc_intent, &options, &nc_result);
    assert(status == COPPER_INTENT_RESOLVE_OK);
    assert(nc_result.all_no_connects_resolved);
    assert(nc_result.usable_for_topology);
    assert(nc_result.all_assets_checked && nc_result.all_assets_resolved);
    arena_destroy(&nc_arena);

    /* Resolver defends against duplicate declarations even when callers
     * construct CopperDesignIntent directly instead of using the parser. */
    nc_intent.no_connect_count = 2u;
    arena_init(&nc_arena, 32768u);
    status = copper_intent_resolve(&nc_arena, &nc_intent, &options, &nc_result);
    assert(status == COPPER_INTENT_RESOLVE_PARTIAL);
    assert(!nc_result.all_no_connects_resolved);
    assert(resolution_has_issue(&nc_result,
        COPPER_INTENT_ISSUE_NO_CONNECT_DUPLICATE));
    arena_destroy(&nc_arena);

    /* A connection and NC declaration for the same pin are independently
     * rejected by the resolver as a defensive check. */
    nc_intent.connection_count = intent.connection_count;
    nc_intent.no_connect_count = 1u;
    arena_init(&nc_arena, 32768u);
    status = copper_intent_resolve(&nc_arena, &nc_intent, &options, &nc_result);
    assert(status == COPPER_INTENT_RESOLVE_PARTIAL);
    assert(!nc_result.all_no_connects_resolved);
    assert(resolution_has_issue(&nc_result,
        COPPER_INTENT_ISSUE_NO_CONNECT_CONNECTION_CONFLICT));
    arena_destroy(&nc_arena);

    /* No asset check means not checked, not verified. Logical topology may
     * still be usable when explicit catalogue pad mappings are present. */
    nc_intent.connection_count = intent.connection_count - 1u;
    CopperIntentResolverOptions no_asset_options = options;
    no_asset_options.check_kicad_assets = false;
    no_asset_options.asset_roots = NULL;
    arena_init(&nc_arena, 32768u);
    status = copper_intent_resolve(&nc_arena, &nc_intent,
                                   &no_asset_options, &nc_result);
    assert(status == COPPER_INTENT_RESOLVE_OK);
    assert(nc_result.usable_for_topology);
    assert(!nc_result.asset_check_requested);
    assert(!nc_result.all_assets_checked);
    assert(!nc_result.all_assets_resolved);
    assert(!nc_result.components[0].assets_checked);
    assert(!nc_result.components[0].assets_resolved);
    arena_destroy(&nc_arena);

    arena_destroy(&arena);
}

int main(void) {
    test_json_extractor();
    test_unknown_intent_fields_rejected();
    test_intent_no_connect_declarations();
    test_intent_and_default_dfm();
    test_dfm_defaults_cannot_relax_fabricator_limits();
    test_sample_intent_file();
    test_intent_resolution();
    puts("Intent pipeline tests passed.");
    return 0;
}
