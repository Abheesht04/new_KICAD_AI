#ifdef NDEBUG
#undef NDEBUG
#endif
#include "electrical_search.h"
#include "engineering_loop.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_loaded_divider_search(void) {
    Arena arena;
    arena_init(&arena, 32768u);
    Circuit circuit;
    assert(circuit_init(&arena, &circuit, 2u, 3u) == CIRCUIT_OK);

    CircuitElement source;
    memset(&source, 0, sizeof(source));
    source.kind = CIRCUIT_VOLTAGE_SOURCE;
    source.reference = "V1";
    source.n1 = 1u;
    source.n2 = 0u;
    source.value_si = 5.0;
    source.has_dc_value = true;
    assert(circuit_add(&circuit, &source) == CIRCUIT_OK);

    CircuitElement top;
    memset(&top, 0, sizeof(top));
    top.kind = CIRCUIT_RESISTOR;
    top.reference = "R1";
    top.n1 = 1u;
    top.n2 = 2u;
    top.value_si = 1000.0;
    assert(circuit_add(&circuit, &top) == CIRCUIT_OK);

    CircuitElement bottom;
    memset(&bottom, 0, sizeof(bottom));
    bottom.kind = CIRCUIT_RESISTOR;
    bottom.reference = "R2";
    bottom.n1 = 2u;
    bottom.n2 = 0u;
    bottom.value_si = 1000.0;
    assert(circuit_add(&circuit, &bottom) == CIRCUIT_OK);
    assert(circuit_validate(&circuit) == CIRCUIT_OK);

    const double values[] = {1000.0, 1200.0, 1500.0, 1800.0, 2200.0};
    CopperElectricalSearchSpec spec = {
        2u, values, sizeof(values) / sizeof(values[0]), 2u, 3.0, 1e-8
    };
    CopperElectricalSearchOptions options = copper_electrical_search_default_options();
    CopperElectricalSearchResult result;
    assert(copper_electrical_search_run(&arena, &circuit, &spec, &options, &result) ==
           COPPER_ELECTRICAL_SEARCH_OK);
    assert(result.candidate_count == 5u);
    assert(result.converged_count == 5u);
    assert(result.feasible_count == 1u);
    assert(result.has_best_candidate && result.target_met);
    assert(result.best_candidate_index == 2u);
    assert(fabs(result.selected_value_si - 1500.0) < 1e-12);
    assert(fabs(result.selected_voltage_v - 3.0) < 1e-8);
    assert(fabs(result.selected_node_voltages_v[2] - 3.0) < 1e-8);
    assert(fabs(circuit.elements[2].value_si - 1000.0) < 1e-12); /* input immutable */
    arena_destroy(&arena);
}

static void test_invalid_candidate_values_are_rejected_individually(void) {
    Arena arena;
    arena_init(&arena, 16384u);
    Circuit circuit;
    assert(circuit_init(&arena, &circuit, 1u, 2u) == CIRCUIT_OK);
    CircuitElement source;
    memset(&source, 0, sizeof(source));
    source.kind = CIRCUIT_VOLTAGE_SOURCE; source.reference = "V1";
    source.n1 = 1u; source.n2 = 0u; source.value_si = 1.0; source.has_dc_value = true;
    assert(circuit_add(&circuit, &source) == CIRCUIT_OK);
    CircuitElement resistor;
    memset(&resistor, 0, sizeof(resistor));
    resistor.kind = CIRCUIT_RESISTOR; resistor.reference = "R1";
    resistor.n1 = 1u; resistor.n2 = 0u; resistor.value_si = 1000.0;
    assert(circuit_add(&circuit, &resistor) == CIRCUIT_OK);
    const double values[] = {0.0, 1000.0, -10.0};
    CopperElectricalSearchSpec spec = {1u, values, 3u, 1u, 1.0, 1e-9};
    CopperElectricalSearchResult result;
    assert(copper_electrical_search_run(&arena, &circuit, &spec, NULL, &result) ==
           COPPER_ELECTRICAL_SEARCH_OK);
    assert(result.converged_count == 1u);
    assert(result.best_candidate_index == 1u);
    arena_destroy(&arena);
}


static void test_generated_topology_to_engineering_search(void) {
    Arena arena;
    arena_init(&arena, 65536u);
    CopperTopology topology;
    assert(copper_topology_init(&arena, 3u, 6u, 3u, 6u, &topology) == COPPER_TOPOLOGY_OK);

    CopperTopologyComponentSpec source_spec = {NULL, "V1", "5V", NULL, "Simulation_SPICE:VDC", NULL};
    CopperTopologyPinSpec source_pins[] = {{"1", "+", "power_out", NULL, false, 0u, false, 0u, NULL}, {"2", "-", "power_in", NULL, false, 0u, false, 0u, NULL}};
    assert(copper_topology_add_component(&topology, &source_spec, source_pins, 2u, NULL) == COPPER_TOPOLOGY_OK);

    PartPinMap r1_maps[] = {{"positive", "1", "1", false, 0u, false, 0u}, {"negative", "2", "2", false, 0u, false, 0u}};
    PartRating r1_rating = {PART_RATING_RESISTANCE, PART_BOUND_NOMINAL,
                            INT64_C(1000000000), PART_UNIT_UOHM, {0}};
    PartRecord r1_part;
    memset(&r1_part, 0, sizeof(r1_part));
    r1_part.id = "R_FIXED_1K"; r1_part.kind = PART_KIND_RESISTOR;
    r1_part.symbol_id = "Device:R"; r1_part.footprint_id = "Resistor_SMD:R_0603_1608Metric";
    r1_part.pins = r1_maps; r1_part.pin_count = 2u;
    r1_part.ratings = &r1_rating; r1_part.rating_count = 1u;
    PartPinMap r2_maps[] = {{"positive", "1", "1", false, 0u, false, 0u}, {"negative", "2", "2", false, 0u, false, 0u}};
    PartRating r2_rating = {PART_RATING_RESISTANCE, PART_BOUND_NOMINAL,
                            INT64_C(1000000000), PART_UNIT_UOHM, {0}};
    PartRecord r2_part = r1_part;
    r2_part.id = "R_VARIABLE_1K"; r2_part.pins = r2_maps; r2_part.ratings = &r2_rating;

    assert(copper_topology_add_resolved_part(&topology, &r1_part, "R1", NULL, "1k", NULL) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_add_resolved_part(&topology, &r2_part, "R2", NULL, "1k", NULL) == COPPER_TOPOLOGY_OK);

    CopperTopologyNetSpec nets[] = {
        {"1", "VIN", "Power"}, {"2", "VOUT", "Default"}, {"3", "GND", "Power"}
    };
    size_t ni[3];
    for (size_t i = 0; i < 3u; ++i)
        assert(copper_topology_add_net(&topology, &nets[i], &ni[i]) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "V1", "1", ni[0]) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "V1", "2", ni[2]) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "R1", "1", ni[0]) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "R1", "2", ni[1]) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "R2", "1", ni[1]) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_connect(&topology, "R2", "2", ni[2]) == COPPER_TOPOLOGY_OK);
    assert(copper_topology_validate(&topology) == COPPER_TOPOLOGY_OK);

    EngineeringComponentBinding bindings[3];
    memset(bindings, 0, sizeof(bindings));
    bindings[0].reference = "V1";
    bindings[0].has_element_template = true;
    bindings[0].element_template.kind = CIRCUIT_VOLTAGE_SOURCE;
    bindings[0].element_template.value_si = 5.0;
    bindings[0].element_template.has_dc_value = true;
    bindings[0].pin_count = 2u; bindings[0].pin_numbers[0] = "1"; bindings[0].pin_numbers[1] = "2";
    bindings[1].reference = "R1"; bindings[1].part = &r1_part;
    bindings[1].pin_count = 2u; bindings[1].pin_numbers[0] = "1"; bindings[1].pin_numbers[1] = "2";
    bindings[2].reference = "R2"; bindings[2].part = &r2_part;
    bindings[2].pin_count = 2u; bindings[2].pin_numbers[0] = "1"; bindings[2].pin_numbers[1] = "2";

    EngineeringLoopOptions engineering_options = engineering_loop_default_options();
    EngineeringLoopResult engineering_result;
    assert(engineering_loop_run(&arena, &topology, bindings, 3u, NULL, NULL, NULL,
                                &engineering_options, &engineering_result) == ENGINEERING_LOOP_OK);
    assert(engineering_result.circuit_built && engineering_result.simulation_converged);

    const double candidates[] = {1000.0, 1200.0, 1500.0, 1800.0, 2200.0};
    CopperElectricalSearchSpec search_spec = {2u, candidates, 5u, 2u, 3.0, 1e-8};
    CopperElectricalSearchResult search_result;
    assert(copper_electrical_search_run(&arena, &engineering_result.circuit,
        &search_spec, NULL, &search_result) == COPPER_ELECTRICAL_SEARCH_OK);
    assert(search_result.target_met && search_result.best_candidate_index == 2u);
    assert(fabs(search_result.selected_voltage_v - 3.0) < 1e-8);
    arena_destroy(&arena);
}

int main(void) {
    test_loaded_divider_search();
    test_invalid_candidate_values_are_rejected_individually();
    test_generated_topology_to_engineering_search();
    puts("electrical search tests: PASS");
    return 0;
}
