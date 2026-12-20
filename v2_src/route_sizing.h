#ifndef COPPER_ROUTE_SIZING_H
#define COPPER_ROUTE_SIZING_H

#include "pcb_physics.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperRouteSizingStatus {
    COPPER_ROUTE_SIZING_OK = 0,
    COPPER_ROUTE_SIZING_ZERO_CURRENT,
    COPPER_ROUTE_SIZING_ERR_ARGUMENT,
    COPPER_ROUTE_SIZING_ERR_RANGE,
    COPPER_ROUTE_SIZING_ERR_MATERIAL,
    COPPER_ROUTE_SIZING_ERR_BUDGET
} CopperRouteSizingStatus;

typedef struct CopperRouteSizingInput {
    double design_current_a;
    uint64_t route_length_upper_nm;
    G2Nm minimum_width_nm;
} CopperRouteSizingInput;

typedef struct CopperRouteSizingOptions {
    const CopperPcbPhysicsMaterial *material;
    int32_t temperature_milli_c;
    G2Nm copper_thickness_nm;

    /* Board-level budgets are split equally across routed nets. */
    double max_total_voltage_drop_v;
    double max_total_loss_w;
    size_t routed_net_count;
} CopperRouteSizingOptions;

typedef struct CopperRouteSizingResult {
    G2Nm required_width_nm;
    double per_net_voltage_budget_v;
    double per_net_loss_budget_w;
    double resistance_limit_from_voltage_ohm;
    double resistance_limit_from_loss_ohm;
    double selected_resistance_limit_ohm;
    double temperature_factor;
} CopperRouteSizingResult;

/*
 * Calculates a conservative first-pass width for one net.
 *
 * Model:
 *   R = rho(T) * L / (t * w)
 *   R_limit = min(V_budget / I, P_budget / I^2)
 *
 * The total board voltage-drop and loss budgets are split equally across
 * routed nets. Route length must be an upper bound, not a straight-line
 * lower bound. The final extracted PCB MNA solve remains authoritative.
 *
 * This does not calculate thermal ampacity or temperature rise; those remain
 * separate checks until a validated thermal/current-density model exists.
 */
CopperRouteSizingStatus copper_route_required_width(
    const CopperRouteSizingInput *input,
    const CopperRouteSizingOptions *options,
    CopperRouteSizingResult *out);

const char *copper_route_sizing_status_name(
    CopperRouteSizingStatus status);

#ifdef __cplusplus
}
#endif

#endif
