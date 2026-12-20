#include "electrical_search.h"
#include "electrical_analysis.h"

#include <math.h>
#include <string.h>

CopperElectricalSearchOptions copper_electrical_search_default_options(void) {
    CopperElectricalSearchOptions options;
    options.mna_options = mna_default_options();
    return options;
}

const char *copper_electrical_search_status_name(CopperElectricalSearchStatus status) {
    switch (status) {
    case COPPER_ELECTRICAL_SEARCH_OK: return "OK";
    case COPPER_ELECTRICAL_SEARCH_NO_CONVERGED_CANDIDATE: return "NO_CONVERGED_CANDIDATE";
    case COPPER_ELECTRICAL_SEARCH_ERR_ARGUMENT: return "ERR_ARGUMENT";
    case COPPER_ELECTRICAL_SEARCH_ERR_MEMORY: return "ERR_MEMORY";
    case COPPER_ELECTRICAL_SEARCH_ERR_MODEL: return "ERR_MODEL";
    default: return "UNKNOWN";
    }
}

CopperElectricalSearchStatus copper_electrical_search_run(
    Arena *result_arena, const Circuit *base_circuit,
    const CopperElectricalSearchSpec *spec,
    const CopperElectricalSearchOptions *options,
    CopperElectricalSearchResult *out) {
    if (!result_arena || !base_circuit || !spec || !out ||
        !spec->candidate_values_si || spec->candidate_count == 0u ||
        spec->variable_element_index >= base_circuit->element_count ||
        spec->target_node == 0u || spec->target_node > base_circuit->node_count ||
        !isfinite(spec->target_voltage_v) ||
        !isfinite(spec->absolute_tolerance_v) || spec->absolute_tolerance_v < 0.0)
        return COPPER_ELECTRICAL_SEARCH_ERR_ARGUMENT;

    memset(out, 0, sizeof(*out));
    const CircuitElement *variable = &base_circuit->elements[spec->variable_element_index];
    if (variable->kind != CIRCUIT_RESISTOR)
        return COPPER_ELECTRICAL_SEARCH_ERR_MODEL;

    out->candidates = (CopperElectricalCandidateResult *)arena_alloc_array(
        result_arena, sizeof(*out->candidates), spec->candidate_count);
    if (!out->candidates) return COPPER_ELECTRICAL_SEARCH_ERR_MEMORY;
    memset(out->candidates, 0, sizeof(*out->candidates) * spec->candidate_count);
    out->candidate_count = spec->candidate_count;
    out->best_candidate_index = SIZE_MAX;

    CopperElectricalSearchOptions defaults = copper_electrical_search_default_options();
    const CopperElectricalSearchOptions *search_options = options ? options : &defaults;

    for (size_t i = 0; i < spec->candidate_count; ++i) {
        CopperElectricalCandidateResult *candidate = &out->candidates[i];
        const double value = spec->candidate_values_si[i];
        candidate->value_si = value;
        candidate->solver_status = MNA_ERR_ARGUMENT;
        if (!isfinite(value) || value <= 0.0) continue;

        Arena scratch;
        arena_init(&scratch, 16u * 1024u);
        Circuit candidate_circuit = *base_circuit;
        candidate_circuit.elements = (CircuitElement *)arena_alloc_array(
            &scratch, sizeof(*candidate_circuit.elements), base_circuit->element_count);
        if (!candidate_circuit.elements) {
            arena_destroy(&scratch);
            out->status = COPPER_ELECTRICAL_SEARCH_ERR_MEMORY;
            return out->status;
        }
        memcpy(candidate_circuit.elements, base_circuit->elements,
               sizeof(*candidate_circuit.elements) * base_circuit->element_count);
        candidate_circuit.element_capacity = base_circuit->element_count;
        candidate_circuit.elements[spec->variable_element_index].value_si = value;

        CopperElectricalAnalysisRequest analysis_request =
            copper_electrical_analysis_dc_request(&search_options->mna_options);
        CopperElectricalAnalysisResult analysis_result;
        CopperElectricalAnalysisStatus analysis_status = copper_electrical_analyze(
            &scratch, &candidate_circuit, &analysis_request, &analysis_result);
        MnaOperatingPoint *operating_point = &analysis_result.result.dc;
        candidate->solver_status = analysis_result.solver_status;
        candidate->converged = analysis_status == COPPER_ELECTRICAL_ANALYSIS_OK &&
                               operating_point->converged &&
                               operating_point->node_voltages_v &&
                               operating_point->node_voltage_count > spec->target_node;
        if (candidate->converged) {
            candidate->measured_voltage_v = operating_point->node_voltages_v[spec->target_node];
            candidate->absolute_error_v = fabs(candidate->measured_voltage_v - spec->target_voltage_v);
            candidate->scaled_residual = operating_point->scaled_residual;
            candidate->solver_iterations = operating_point->iterations;
            candidate->feasible = candidate->absolute_error_v <= spec->absolute_tolerance_v;
            ++out->converged_count;
            if (candidate->feasible) ++out->feasible_count;

            /* Deterministic objective: minimize absolute target error. Exact ties
               retain the earlier candidate in the caller-provided ordering. */
            if (!out->has_best_candidate ||
                candidate->absolute_error_v < out->selected_absolute_error_v) {
                double *voltage_copy = (double *)arena_alloc_array(
                    result_arena, sizeof(double), operating_point->node_voltage_count);
                if (!voltage_copy) {
                    arena_destroy(&scratch);
                    out->status = COPPER_ELECTRICAL_SEARCH_ERR_MEMORY;
                    return out->status;
                }
                memcpy(voltage_copy, operating_point->node_voltages_v,
                       sizeof(double) * operating_point->node_voltage_count);
                out->selected_node_voltages_v = voltage_copy;
                out->selected_node_voltage_count = operating_point->node_voltage_count;
                out->best_candidate_index = i;
                out->has_best_candidate = true;
                out->target_met = candidate->feasible;
                out->selected_value_si = value;
                out->selected_voltage_v = candidate->measured_voltage_v;
                out->selected_absolute_error_v = candidate->absolute_error_v;
            }
        }
        arena_destroy(&scratch);
    }

    out->status = out->has_best_candidate
        ? COPPER_ELECTRICAL_SEARCH_OK
        : COPPER_ELECTRICAL_SEARCH_NO_CONVERGED_CANDIDATE;
    return out->status;
}
