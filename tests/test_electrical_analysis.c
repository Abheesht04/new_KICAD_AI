#include "electrical_analysis.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void build_test_circuit(Arena *arena, Circuit *circuit) {
    assert(circuit_init(arena, circuit, 1u, 2u) == CIRCUIT_OK);

    CircuitElement source;
    memset(&source, 0, sizeof(source));
    source.kind = CIRCUIT_VOLTAGE_SOURCE;
    source.reference = "V1";
    source.n1 = 1u;
    source.n2 = 0u;
    source.value_si = 5.0;
    source.has_dc_value = true;
    source.ac_value = cplx(1.0, 0.0);
    assert(circuit_add(circuit, &source) == CIRCUIT_OK);

    CircuitElement resistor;
    memset(&resistor, 0, sizeof(resistor));
    resistor.kind = CIRCUIT_RESISTOR;
    resistor.reference = "R1";
    resistor.n1 = 1u;
    resistor.n2 = 0u;
    resistor.value_si = 1000.0;
    assert(circuit_add(circuit, &resistor) == CIRCUIT_OK);
    assert(circuit_validate(circuit) == CIRCUIT_OK);
}

static void test_dc_and_ac_dispatch(void) {
    Arena arena;
    arena_init(&arena, 32768u);
    Circuit circuit;
    build_test_circuit(&arena, &circuit);

    MnaOptions dc_options = mna_default_options();
    CopperElectricalAnalysisRequest dc_request =
        copper_electrical_analysis_dc_request(&dc_options);
    CopperElectricalAnalysisResult dc_result;
    assert(copper_electrical_analyze(&arena, &circuit, &dc_request,
                                     &dc_result) == COPPER_ELECTRICAL_ANALYSIS_OK);
    assert(dc_result.attempted && dc_result.converged);
    assert(dc_result.mode == COPPER_ELECTRICAL_ANALYSIS_DC_OPERATING_POINT);
    assert(dc_result.result.dc.node_voltage_count == 2u);
    assert(fabs(dc_result.result.dc.node_voltages_v[1] - 5.0) < 1e-8);

    CopperElectricalAnalysisRequest ac_request =
        copper_electrical_analysis_ac_request(&dc_result.result.dc, 1000.0);
    CopperElectricalAnalysisResult ac_result;
    assert(copper_electrical_analyze(&arena, &circuit, &ac_request,
                                     &ac_result) == COPPER_ELECTRICAL_ANALYSIS_OK);
    assert(ac_result.attempted && ac_result.converged);
    assert(ac_result.mode == COPPER_ELECTRICAL_ANALYSIS_AC);
    assert(fabs(ac_result.result.ac.node_voltages_v[1].re - 1.0) < 1e-8);
    assert(fabs(ac_result.result.ac.node_voltages_v[1].im) < 1e-8);

    CopperElectricalAnalysisRequest invalid_ac_request =
        copper_electrical_analysis_ac_request(NULL, 1000.0);
    CopperElectricalAnalysisResult invalid_ac_result;
    assert(copper_electrical_analyze(&arena, &circuit, &invalid_ac_request,
                                     &invalid_ac_result) ==
           COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT);
    assert(!invalid_ac_result.attempted);
    arena_destroy(&arena);
}

static void test_transient_dispatch_and_argument_contract(void) {
    Arena arena;
    arena_init(&arena, 32768u);
    Circuit circuit;
    build_test_circuit(&arena, &circuit);

    MnaTransientOptions transient_options = mna_default_transient_options();
    transient_options.time_step_s = 1.0e-5;
    transient_options.stop_time_s = 1.0e-4;
    transient_options.max_steps = 16u;
    CopperElectricalAnalysisRequest transient_request =
        copper_electrical_analysis_transient_request(&transient_options);
    CopperElectricalAnalysisResult transient_result;
    assert(copper_electrical_analyze(&arena, &circuit, &transient_request,
                                     &transient_result) == COPPER_ELECTRICAL_ANALYSIS_OK);
    assert(transient_result.attempted && transient_result.converged);
    assert(transient_result.mode == COPPER_ELECTRICAL_ANALYSIS_TRANSIENT);
    assert(transient_result.result.transient.steps == 11u);

    CopperElectricalAnalysisRequest invalid_request;
    memset(&invalid_request, 0, sizeof(invalid_request));
    invalid_request.mode = (CopperElectricalAnalysisMode)99;
    CopperElectricalAnalysisResult invalid_result;
    assert(copper_electrical_analyze(&arena, &circuit, &invalid_request,
                                     &invalid_result) == COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT);
    assert(!invalid_result.attempted);
    assert(invalid_result.status == COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT);
    assert(strcmp(copper_electrical_analysis_mode_name(
                      COPPER_ELECTRICAL_ANALYSIS_TRANSIENT), "TRANSIENT") == 0);
    arena_destroy(&arena);
}

int main(void) {
    test_dc_and_ac_dispatch();
    test_transient_dispatch_and_argument_contract();
    puts("electrical analysis tests: PASS");
    return 0;
}
