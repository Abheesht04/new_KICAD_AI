#ifndef COPPER_ELECTRICAL_SEARCH_H
#define COPPER_ELECTRICAL_SEARCH_H

#include "arena.h"
#include "circuit.h"
#include "mna.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperElectricalSearchStatus {
    COPPER_ELECTRICAL_SEARCH_OK = 0,
    COPPER_ELECTRICAL_SEARCH_NO_CONVERGED_CANDIDATE,
    COPPER_ELECTRICAL_SEARCH_ERR_ARGUMENT,
    COPPER_ELECTRICAL_SEARCH_ERR_MEMORY,
    COPPER_ELECTRICAL_SEARCH_ERR_MODEL
} CopperElectricalSearchStatus;

typedef struct CopperElectricalSearchSpec {
    size_t variable_element_index;
    const double *candidate_values_si;
    size_t candidate_count;
    uint32_t target_node;
    double target_voltage_v;
    double absolute_tolerance_v;
} CopperElectricalSearchSpec;

typedef struct CopperElectricalCandidateResult {
    double value_si;
    MnaStatus solver_status;
    bool converged;
    bool feasible;
    double measured_voltage_v;
    double absolute_error_v;
    double scaled_residual;
    uint32_t solver_iterations;
} CopperElectricalCandidateResult;

typedef struct CopperElectricalSearchOptions {
    MnaOptions mna_options;
} CopperElectricalSearchOptions;

typedef struct CopperElectricalSearchResult {
    CopperElectricalSearchStatus status;
    CopperElectricalCandidateResult *candidates;
    size_t candidate_count;
    size_t converged_count;
    size_t feasible_count;
    size_t best_candidate_index;
    bool has_best_candidate;
    bool target_met;
    double selected_value_si;
    double selected_voltage_v;
    double selected_absolute_error_v;
    double *selected_node_voltages_v;
    size_t selected_node_voltage_count;
} CopperElectricalSearchResult;

CopperElectricalSearchOptions copper_electrical_search_default_options(void);
CopperElectricalSearchStatus copper_electrical_search_run(
    Arena *result_arena, const Circuit *base_circuit,
    const CopperElectricalSearchSpec *spec,
    const CopperElectricalSearchOptions *options,
    CopperElectricalSearchResult *out);
const char *copper_electrical_search_status_name(CopperElectricalSearchStatus status);

#ifdef __cplusplus
}
#endif
#endif
