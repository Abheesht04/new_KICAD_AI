#include "electrical_analysis.h"

#include <math.h>
#include <string.h>

CopperElectricalAnalysisRequest copper_electrical_analysis_dc_request(
    const MnaOptions *options) {
    CopperElectricalAnalysisRequest request;
    memset(&request, 0, sizeof(request));
    request.mode = COPPER_ELECTRICAL_ANALYSIS_DC_OPERATING_POINT;
    request.dc_options = options;
    return request;
}

CopperElectricalAnalysisRequest copper_electrical_analysis_ac_request(
    const MnaOperatingPoint *operating_point, double frequency_hz) {
    CopperElectricalAnalysisRequest request;
    memset(&request, 0, sizeof(request));
    request.mode = COPPER_ELECTRICAL_ANALYSIS_AC;
    request.dc_operating_point = operating_point;
    request.frequency_hz = frequency_hz;
    return request;
}

CopperElectricalAnalysisRequest copper_electrical_analysis_transient_request(
    const MnaTransientOptions *options) {
    CopperElectricalAnalysisRequest request;
    memset(&request, 0, sizeof(request));
    request.mode = COPPER_ELECTRICAL_ANALYSIS_TRANSIENT;
    request.transient_options = options;
    return request;
}

CopperElectricalAnalysisStatus copper_electrical_analyze(
    Arena *result_arena, const Circuit *circuit,
    const CopperElectricalAnalysisRequest *request,
    CopperElectricalAnalysisResult *out) {
    MnaStatus solver_status = MNA_ERR_ARGUMENT;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->status = COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT;
        out->solver_status = MNA_ERR_ARGUMENT;
    }
    if (result_arena == NULL || circuit == NULL || request == NULL || out == NULL)
        return COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT;

    out->mode = request->mode;
    out->node_count = circuit->node_count;
    out->element_count = circuit->element_count;

    switch (request->mode) {
    case COPPER_ELECTRICAL_ANALYSIS_DC_OPERATING_POINT:
        out->attempted = true;
        solver_status = mna_solve_dc(result_arena, circuit,
                                     request->dc_options, &out->result.dc);
        out->converged = solver_status == MNA_OK && out->result.dc.converged;
        break;

    case COPPER_ELECTRICAL_ANALYSIS_AC:
        if (request->dc_operating_point == NULL ||
            !(request->frequency_hz > 0.0) ||
            !isfinite(request->frequency_hz))
            return COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT;
        out->attempted = true;
        solver_status = mna_solve_ac(result_arena, circuit,
                                     request->dc_operating_point,
                                     request->frequency_hz, &out->result.ac);
        out->converged = solver_status == MNA_OK;
        break;

    case COPPER_ELECTRICAL_ANALYSIS_TRANSIENT: {
        MnaTransientOptions defaults;
        const MnaTransientOptions *options = request->transient_options;
        if (options == NULL) {
            defaults = mna_default_transient_options();
            options = &defaults;
        }
        out->attempted = true;
        solver_status = mna_solve_transient(result_arena, circuit,
                                            options, &out->result.transient);
        out->converged = solver_status == MNA_OK &&
                         out->result.transient.steps > 0u;
        break;
    }

    default:
        return COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT;
    }

    out->solver_status = solver_status;
    if (solver_status == MNA_OK && out->converged) {
        out->status = COPPER_ELECTRICAL_ANALYSIS_OK;
        return COPPER_ELECTRICAL_ANALYSIS_OK;
    }

    if (solver_status == MNA_OK)
        out->solver_status = MNA_ERR_NOT_CONVERGED;
    out->status = COPPER_ELECTRICAL_ANALYSIS_ERR_SOLVER;
    return COPPER_ELECTRICAL_ANALYSIS_ERR_SOLVER;
}

const char *copper_electrical_analysis_mode_name(
    CopperElectricalAnalysisMode mode) {
    switch (mode) {
    case COPPER_ELECTRICAL_ANALYSIS_DC_OPERATING_POINT: return "DC_OPERATING_POINT";
    case COPPER_ELECTRICAL_ANALYSIS_AC: return "AC";
    case COPPER_ELECTRICAL_ANALYSIS_TRANSIENT: return "TRANSIENT";
    default: return "UNKNOWN";
    }
}

const char *copper_electrical_analysis_status_name(
    CopperElectricalAnalysisStatus status) {
    switch (status) {
    case COPPER_ELECTRICAL_ANALYSIS_OK: return "OK";
    case COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT: return "ERR_ARGUMENT";
    case COPPER_ELECTRICAL_ANALYSIS_ERR_SOLVER: return "ERR_SOLVER";
    default: return "UNKNOWN";
    }
}
