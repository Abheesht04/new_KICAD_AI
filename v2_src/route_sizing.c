#include "route_sizing.h"

#include <math.h>
#include <string.h>

CopperRouteSizingStatus copper_route_required_width(
    const CopperRouteSizingInput *input,
    const CopperRouteSizingOptions *options,
    CopperRouteSizingResult *out)
{
    if (out)
        memset(out, 0, sizeof(*out));

    if (!input || !options || !out ||
        input->design_current_a < 0.0 ||
        !isfinite(input->design_current_a) ||
        input->minimum_width_nm <= 0 ||
        input->minimum_width_nm > G2_COORD_MAX_NM ||
        options->temperature_milli_c < -273150 ||
        options->copper_thickness_nm <= 0 ||
        options->routed_net_count == 0u ||
        !isfinite(options->max_total_voltage_drop_v) ||
        !isfinite(options->max_total_loss_w) ||
        options->max_total_voltage_drop_v <= 0.0 ||
        options->max_total_loss_w <= 0.0) {
        return COPPER_ROUTE_SIZING_ERR_ARGUMENT;
    }

    out->required_width_nm = input->minimum_width_nm;

    if (input->design_current_a == 0.0)
        return COPPER_ROUTE_SIZING_ZERO_CURRENT;

    if (input->route_length_upper_nm == 0u)
        return COPPER_ROUTE_SIZING_ERR_RANGE;

    const CopperPcbPhysicsMaterial *material = options->material;
    uint64_t temperature_factor_numerator = 0u;
    if (copper_pcb_physics_temperature_factor(
            material, options->temperature_milli_c,
            &temperature_factor_numerator) != COPPER_PCB_PHYSICS_OK) {
        return COPPER_ROUTE_SIZING_ERR_MATERIAL;
    }

    out->per_net_voltage_budget_v =
        options->max_total_voltage_drop_v /
        (double)options->routed_net_count;
    out->per_net_loss_budget_w =
        options->max_total_loss_w /
        (double)options->routed_net_count;

    double current_squared =
        input->design_current_a * input->design_current_a;
    if (!isfinite(current_squared) || current_squared <= 0.0 ||
        out->per_net_voltage_budget_v <= 0.0 ||
        out->per_net_loss_budget_w <= 0.0) {
        return COPPER_ROUTE_SIZING_ERR_BUDGET;
    }

    out->resistance_limit_from_voltage_ohm =
        out->per_net_voltage_budget_v / input->design_current_a;
    out->resistance_limit_from_loss_ohm =
        out->per_net_loss_budget_w / current_squared;

    out->selected_resistance_limit_ohm =
        out->resistance_limit_from_voltage_ohm <
                out->resistance_limit_from_loss_ohm
            ? out->resistance_limit_from_voltage_ohm
            : out->resistance_limit_from_loss_ohm;

    if (!isfinite(out->selected_resistance_limit_ohm) ||
        out->selected_resistance_limit_ohm <= 0.0) {
        return COPPER_ROUTE_SIZING_ERR_BUDGET;
    }

    const long double temperature_factor =
        (long double)temperature_factor_numerator /
        (long double)COPPER_PCB_TEMPERATURE_FACTOR_DENOMINATOR;
    out->temperature_factor = (double)temperature_factor;

    long double rho_pico_ohm_m =
        (long double)material->resistivity_pico_ohm_m_at_reference *
        temperature_factor;

    /* pOhm*m + nm dimensions reduce the SI conversion to 1e-3. */
    long double numerator =
        rho_pico_ohm_m * 0.001L *
        (long double)input->route_length_upper_nm;
    long double denominator =
        (long double)options->copper_thickness_nm *
        (long double)out->selected_resistance_limit_ohm;

    if (denominator <= 0.0L)
        return COPPER_ROUTE_SIZING_ERR_RANGE;

    long double required = numerator / denominator;
    if (!isfinite((double)required) || required < 0.0L ||
        required > (long double)G2_COORD_MAX_NM) {
        return COPPER_ROUTE_SIZING_ERR_RANGE;
    }

    G2Nm width = (G2Nm)required;
    if ((long double)width < required) {
        if (width == INT64_MAX)
            return COPPER_ROUTE_SIZING_ERR_RANGE;
        ++width;
    }

    if (width < input->minimum_width_nm)
        width = input->minimum_width_nm;

    out->required_width_nm = width;
    return COPPER_ROUTE_SIZING_OK;
}

const char *copper_route_sizing_status_name(
    CopperRouteSizingStatus status)
{
    switch (status) {
        case COPPER_ROUTE_SIZING_OK:
            return "ok";
        case COPPER_ROUTE_SIZING_ZERO_CURRENT:
            return "zero-current";
        case COPPER_ROUTE_SIZING_ERR_ARGUMENT:
            return "argument";
        case COPPER_ROUTE_SIZING_ERR_RANGE:
            return "range";
        case COPPER_ROUTE_SIZING_ERR_MATERIAL:
            return "material";
        case COPPER_ROUTE_SIZING_ERR_BUDGET:
            return "budget";
        default:
            return "unknown";
    }
}
