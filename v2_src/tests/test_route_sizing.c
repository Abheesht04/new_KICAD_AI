#ifdef NDEBUG
#undef NDEBUG
#endif
#include "route_sizing.h"

#include <assert.h>
#include <stdio.h>

static void test_electrical_width_is_per_net_and_monotonic(void)
{
    CopperPcbPhysicsConfig physics;
    copper_pcb_physics_config_init(&physics);

    CopperRouteSizingOptions options = {
        &physics.material,
        20000,
        35000,
        0.010,
        0.050,
        2u
    };

    CopperRouteSizingInput input = {
        0.100,
        20000000u,
        100000
    };

    CopperRouteSizingResult low_current;
    assert(copper_route_required_width(
               &input, &options, &low_current) == COPPER_ROUTE_SIZING_OK);
    assert(low_current.required_width_nm == 197029);
    assert(low_current.per_net_voltage_budget_v == 0.005);
    assert(low_current.per_net_loss_budget_w == 0.025);

    input.design_current_a = 0.200;
    CopperRouteSizingResult high_current;
    assert(copper_route_required_width(
               &input, &options, &high_current) == COPPER_ROUTE_SIZING_OK);
    assert(high_current.required_width_nm > low_current.required_width_nm);

    input.design_current_a = 0.100;
    input.route_length_upper_nm = 40000000u;
    CopperRouteSizingResult long_route;
    assert(copper_route_required_width(
               &input, &options, &long_route) == COPPER_ROUTE_SIZING_OK);
    assert(long_route.required_width_nm > low_current.required_width_nm);

    options.routed_net_count = 4u;
    CopperRouteSizingResult tighter_budget;
    assert(copper_route_required_width(
               &input, &options, &tighter_budget) == COPPER_ROUTE_SIZING_OK);
    assert(tighter_budget.required_width_nm > long_route.required_width_nm);
}

static void test_temperature_and_minimum_width(void)
{
    CopperPcbPhysicsConfig physics;
    copper_pcb_physics_config_init(&physics);

    CopperRouteSizingOptions options = {
        &physics.material,
        20000,
        35000,
        0.020,
        0.100,
        1u
    };

    CopperRouteSizingInput input = {
        0.010,
        1000000u,
        250000
    };

    CopperRouteSizingResult at_reference;
    assert(copper_route_required_width(
               &input, &options, &at_reference) == COPPER_ROUTE_SIZING_OK);
    assert(at_reference.required_width_nm == 250000);

    options.temperature_milli_c = 80000;
    CopperRouteSizingResult hot;
    assert(copper_route_required_width(
               &input, &options, &hot) == COPPER_ROUTE_SIZING_OK);
    assert(hot.temperature_factor > 1.0);
    assert(hot.required_width_nm == 250000);
}

static void test_invalid_inputs(void)
{
    CopperPcbPhysicsConfig physics;
    copper_pcb_physics_config_init(&physics);

    CopperRouteSizingOptions options = {
        &physics.material, 20000, 35000, 0.010, 0.050, 2u
    };
    CopperRouteSizingInput input = {0.100, 20000000u, 100000};
    CopperRouteSizingResult result;

    options.routed_net_count = 0u;
    assert(copper_route_required_width(
               &input, &options, &result) == COPPER_ROUTE_SIZING_ERR_ARGUMENT);

    options.routed_net_count = 2u;
    input.design_current_a = 0.0;
    assert(copper_route_required_width(
               &input, &options, &result) == COPPER_ROUTE_SIZING_ZERO_CURRENT);
    assert(result.required_width_nm == input.minimum_width_nm);

    input.design_current_a = 0.1;
    options.copper_thickness_nm = 0;
    assert(copper_route_required_width(
               &input, &options, &result) == COPPER_ROUTE_SIZING_ERR_ARGUMENT);

    options.copper_thickness_nm = 35000;
    options.temperature_milli_c = -273151;
    assert(copper_route_required_width(
               &input, &options, &result) == COPPER_ROUTE_SIZING_ERR_ARGUMENT);

    options.temperature_milli_c = 20000;
    physics.material.temperature_coefficient_ppm_per_c = 500000u;
    assert(copper_route_required_width(
               &input, &options, &result) == COPPER_ROUTE_SIZING_ERR_MATERIAL);
    physics.material.temperature_coefficient_ppm_per_c = 3930u;
    input.minimum_width_nm = G2_COORD_MAX_NM + 1;
    assert(copper_route_required_width(
               &input, &options, &result) == COPPER_ROUTE_SIZING_ERR_ARGUMENT);
}

int main(void)
{
    test_electrical_width_is_per_net_and_monotonic();
    test_temperature_and_minimum_width();
    test_invalid_inputs();
    puts("route sizing tests: PASS");
    return 0;
}
