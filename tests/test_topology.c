#ifdef NDEBUG
#undef NDEBUG
#endif
#include "topology.h"
#include "topology_json.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_topology_from_schematic_and_netlist(void) {
    Arena arena;
    SchematicIR schematic;
    SchematicDiag sd;
    KicadNetlist netlist;
    KicadNetlistDiag nd;
    CopperTopology topology;
    static const char net_text[] =
        "(export (version \"E\")"
        " (components (comp (ref \"R1\") (value \"10k\")"
        " (libsource (lib \"Device\") (part \"R\"))))"
        " (nets (net (code \"1\") (name \"SIGNAL\") (class \"Default\")"
        "   (node (ref \"R1\") (pin \"1\") (pintype \"passive\")))"
        "  (net (code \"2\") (name \"GND\") (class \"Default\")"
        "   (node (ref \"R1\") (pin \"2\") (pintype \"passive\")))))";
    const char *fixture = COPPER_TEST_SOURCE_DIR "/tests/fixtures/sample_resistor_lol/sample_resistor_lol.kicad_sch";
    arena_init(&arena, 65536);
    assert(schematic_load_kicad(fixture, &arena, &schematic, &sd) == SCHEMATIC_OK);
    assert(kicad_netlist_parse(&arena, net_text, sizeof(net_text)-1u, &netlist, &nd) == KICAD_NETLIST_OK);
    CopperTopologyStatus st = copper_topology_build(&arena, &schematic, &netlist, &topology);
    /* The netlist only assigns represented terminals. Any omitted schematic
     * pins remain UNASSIGNED until explicit KiCad no-connect marker mapping is
     * implemented; do not silently promote them to NC. */
    assert(st == COPPER_TOPOLOGY_INCOMPLETE);
    assert(topology.component_count == schematic.symbol_count);
    assert(topology.net_count == 2);
    assert(topology.connection_count == 2);
    const CopperTopologyTerminal *p1 = copper_topology_find_terminal(&topology, "R1", "1");
    const CopperTopologyTerminal *p2 = copper_topology_find_terminal(&topology, "R1", "2");
    assert(p1 && p1->net_index != COPPER_TOPOLOGY_NO_NET);
    assert(p2 && p2->net_index != COPPER_TOPOLOGY_NO_NET);
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_INCOMPLETE);
    assert(strcmp(topology.nets[p1->net_index].name, "SIGNAL") == 0);
    assert(strcmp(topology.nets[p2->net_index].name, "GND") == 0);
    size_t length = 0;
    char *json = copper_topology_json_to_string(&topology, &length);
    assert(json && length > 0);
    assert(strstr(json, "\"schema\":\"copper.topology\"") != NULL);
    assert(strstr(json, "\"reference\":\"R1\"") != NULL);
    free(json);
    arena_destroy(&arena);
}

static void test_topology_without_netlist_is_incomplete(void) {
    Arena arena;
    SchematicIR schematic;
    SchematicDiag diag;
    CopperTopology topology;
    const char *fixture = COPPER_TEST_SOURCE_DIR "/tests/fixtures/sample_resistor_lol/sample_resistor_lol.kicad_sch";
    arena_init(&arena, 65536);
    assert(schematic_load_kicad(fixture, &arena, &schematic, &diag) == SCHEMATIC_OK);
    assert(copper_topology_build(&arena, &schematic, NULL, &topology) == COPPER_TOPOLOGY_INCOMPLETE);
    assert(!topology.complete);
    assert(topology.component_count == schematic.symbol_count);
    assert(topology.net_count == 0);
    assert(topology.issue_count == 1);
    arena_destroy(&arena);
}


static void test_generated_topology_builder(void) {
    Arena arena;
    CopperTopology topology;
    CopperTopologyComponentSpec component = {
        "uuid-u1", "U1", "MCU", NULL, "MCU_Generic:MCU", "Package_QFP:TQFP-32"
    };
    CopperTopologyPinSpec pins[] = {
        {"1", "VDD", "power_in", "1", false, 0u, false, 0u, NULL},
        {"2", "GPIO1", "bidirectional", "2", false, 0u, false, 0u, NULL}
    };
    CopperTopologyNetSpec net = {"1", "VDD_3V3", "Power"};
    size_t net_index = 0;
    arena_init(&arena, 8192);
    assert(copper_topology_init(&arena, 2, 4, 2, 4, &topology) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_component(&topology, &component, pins, 2, NULL) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_net(&topology, &net, &net_index) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "U1", "1", net_index) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_INCOMPLETE);
    assert(copper_topology_mark_no_connect(&topology, "U1", "2") == COPPER_TOPOLOGY_OK);
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_find_terminal(&topology, "U1", "1")->net_index == net_index);
    assert(copper_topology_connect(&topology, "U1", "1", net_index) ==
           COPPER_TOPOLOGY_ERR_DUPLICATE_PIN_ASSIGNMENT);
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_INCOMPLETE);
    arena_destroy(&arena);
}


static void test_topology_from_resolved_catalogue_part(void) {
    Arena arena;
    CopperTopology topology;
    PartPinMap maps[2] = {
        {"anode", "1", "1", false, 0u, false, 0u},
        {"cathode", "2", "2", false, 0u, false, 0u}
    };
    PartRecord part;
    memset(&part, 0, sizeof(part));
    part.id = "led_red_0603";
    part.kind = PART_KIND_DIODE;
    part.symbol_id = "Device:LED";
    part.footprint_id = "LED_SMD:LED_0603_1608Metric";
    part.pins = maps;
    part.pin_count = 2;
    CopperTopologyNetSpec net = {"1", "LED_A", "Default"};
    size_t net_index;
    arena_init(&arena, 8192);
    assert(copper_topology_init(&arena, 1, 2, 1, 2, &topology) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_resolved_part(&topology, &part, "D1", "uuid-d1",
                                              "RED", NULL) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_net(&topology, &net, &net_index) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "D1", "1", net_index) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_mark_no_connect(&topology, "D1", "2") == COPPER_TOPOLOGY_OK);
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_OK);
    const CopperTopologyComponent *d1 = copper_topology_find_component(&topology, "D1");
    assert(d1 && strcmp(d1->part_id, "led_red_0603") == 0);
    const CopperTopologyTerminal *anode = copper_topology_find_terminal(&topology, "D1", "1");
    assert(anode && strcmp(anode->footprint_pad, "1") == 0);
    arena_destroy(&arena);
}



static void test_R2_05_topology_preserves_pin_electrical_metadata(void) {
    Arena arena;
    CopperTopology topology;
    PartPinMap map = {"VIN", "1", "1", true, 1u, true, 1u};
    PartPinElectricalSpec pin_spec;
    PartRecord part;
    memset(&pin_spec, 0, sizeof(pin_spec));
    pin_spec.symbol_unit = 1u;
    pin_spec.body_style = 1u;
    pin_spec.symbol_pin = "1";
    pin_spec.role = PART_PIN_ROLE_POWER_IN;
    pin_spec.has_operating_min_uv = true;
    pin_spec.operating_min_uv = 4500000;
    pin_spec.has_operating_max_uv = true;
    pin_spec.operating_max_uv = 12000000;
    pin_spec.source.url = "https://example.invalid/regulator.pdf";
    pin_spec.source.document = "REG5V Datasheet";
    pin_spec.source.revision = "Rev A";
    pin_spec.source.page = 8u;
    pin_spec.source.status = PART_SOURCE_UNVERIFIED;

    memset(&part, 0, sizeof(part));
    part.id = "regulator_test";
    part.kind = PART_KIND_IC;
    part.symbol_id = "Regulator:REG5V";
    part.footprint_id = "Package_TO_SOT_SMD:SOT-223";
    part.pins = &map;
    part.pin_count = 1u;
    part.pin_specs = &pin_spec;
    part.pin_spec_count = 1u;
    part.companion_metadata_status = PART_COMPANION_METADATA_PARTIAL;

    arena_init(&arena, 8192u);
    assert(copper_topology_init(&arena, 1u, 1u, 1u, 1u, &topology) ==
           COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_resolved_part(&topology, &part, "U1", "uuid-u1",
                                             "REG5V", NULL) == COPPER_TOPOLOGY_OK);
    const CopperTopologyTerminal *vin =
        copper_topology_find_terminal(&topology, "U1", "1");
    assert(vin != NULL);
    assert(vin->has_symbol_unit && vin->symbol_unit == 1u);
    assert(vin->has_body_style && vin->body_style == 1u);
    assert(vin->has_part_electrical_spec);
    assert(vin->part_electrical_spec.role == PART_PIN_ROLE_POWER_IN);
    assert(vin->part_electrical_spec.has_operating_min_uv);
    assert(vin->part_electrical_spec.operating_min_uv == 4500000);
    assert(vin->part_electrical_spec.source.status == PART_SOURCE_UNVERIFIED);

    size_t json_length = 0u;
    char *json = copper_topology_json_to_string(&topology, &json_length);
    assert(json && json_length > 0u);
    assert(strstr(json, "\"role\":\"power_in\"") != NULL);
    assert(strstr(json, "\"operating_min_uv\":4500000") != NULL);
    assert(strstr(json, "REG5V Datasheet") != NULL);
    free(json);
    arena_destroy(&arena);
}

static void test_topology_validate_detects_corrupt_connection_index(void) {
    Arena arena;
    CopperTopology topology;
    CopperTopologyComponentSpec component = {"u", "R1", "1k", NULL, "Device:R", NULL};
    CopperTopologyPinSpec pins[] = {{"1", "1", "passive", "1", false, 0u, false, 0u, NULL}, {"2", "2", "passive", "2", false, 0u, false, 0u, NULL}};
    CopperTopologyNetSpec net = {"1", "N1", "Default"};
    size_t net_index = 0;
    arena_init(&arena, 8192u);
    assert(copper_topology_init(&arena, 1u, 2u, 1u, 2u, &topology) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_component(&topology, &component, pins, 2u, NULL) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_net(&topology, &net, &net_index) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "R1", "1", net_index) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_mark_no_connect(&topology, "R1", "2") == COPPER_TOPOLOGY_OK);
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_OK);
    topology.nets[0].connection_count = 7u;
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_ERR_ARGUMENT);
    arena_destroy(&arena);
}


static void test_topology_json_terminal_states(void) {
    Arena arena;
    CopperTopology topology;
    CopperTopologyComponentSpec component = {
        "uuid-u1", "U1", "TEST", NULL, "Device:U", "Package_SO:SOIC-8"
    };
    CopperTopologyPinSpec pins[] = {
        {"1", "VCC", "power_in", "1", false, 0u, false, 0u, NULL},
        {"2", "NC", "no_connect", "2", false, 0u, false, 0u, NULL},
        {"3", "GPIO", "bidirectional", "3", false, 0u, false, 0u, NULL}
    };
    CopperTopologyNetSpec net = {"1", "VCC", "Power"};
    size_t net_index = 0u;

    arena_init(&arena, 8192u);
    assert(copper_topology_init(&arena, 1u, 3u, 1u, 3u, &topology) ==
           COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_component(&topology, &component, pins, 3u,
                                         NULL) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_net(&topology, &net, &net_index) ==
           COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "U1", "1", net_index) ==
           COPPER_TOPOLOGY_OK);
    assert(copper_topology_mark_no_connect(&topology, "U1", "2") ==
           COPPER_TOPOLOGY_OK);
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_INCOMPLETE);

    size_t json_length = 0u;
    char *json = copper_topology_json_to_string(&topology, &json_length);
    assert(json != NULL && json_length > 0u);
    assert(strstr(json, "\"state\":\"connected\"") != NULL);
    assert(strstr(json, "\"state\":\"no_connect\"") != NULL);
    assert(strstr(json, "\"state\":\"unassigned\"") != NULL);
    assert(strstr(json, "\"connected_terminals\":1") != NULL);
    assert(strstr(json, "\"no_connect_terminals\":1") != NULL);
    assert(strstr(json, "\"unassigned_terminals\":1") != NULL);
    assert(strstr(json, "\"status\":\"incomplete\"") != NULL);

    free(json);
    arena_destroy(&arena);
}

int main(void) {
    test_topology_from_schematic_and_netlist();
    test_R2_05_topology_preserves_pin_electrical_metadata();
    test_topology_without_netlist_is_incomplete();
    test_generated_topology_builder();
    test_topology_from_resolved_catalogue_part();
    test_topology_validate_detects_corrupt_connection_index();
    test_topology_json_terminal_states();
    puts("Topology tests passed");
    return 0;
}
