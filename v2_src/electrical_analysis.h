#ifndef COPPER_ELECTRICAL_ANALYSIS_H
#define COPPER_ELECTRICAL_ANALYSIS_H

/* Common entry point and result contract for circuit-level analyses.
 * The numerical kernels remain implemented by MNA; this module standardizes
 * dispatch, status reporting, and result metadata for all callers. */

#include "circuit.h"
#include "mna.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperElectricalAnalysisMode {
    COPPER_ELECTRICAL_ANALYSIS_DC_OPERATING_POINT = 0,
    COPPER_ELECTRICAL_ANALYSIS_AC,
    COPPER_ELECTRICAL_ANALYSIS_TRANSIENT
} CopperElectricalAnalysisMode;

typedef enum CopperElectricalAnalysisStatus {
    COPPER_ELECTRICAL_ANALYSIS_OK = 0,
    COPPER_ELECTRICAL_ANALYSIS_ERR_ARGUMENT,
    COPPER_ELECTRICAL_ANALYSIS_ERR_SOLVER
} CopperElectricalAnalysisStatus;

typedef struct CopperElectricalAnalysisRequest {
    CopperElectricalAnalysisMode mode;
    const MnaOptions *dc_options;
    const MnaOperatingPoint *dc_operating_point; /* required for AC */
    double frequency_hz;                         /* required for AC */
    const MnaTransientOptions *transient_options;
} CopperElectricalAnalysisRequest;

typedef struct CopperElectricalAnalysisResult {
    CopperElectricalAnalysisMode mode;
    CopperElectricalAnalysisStatus status;
    MnaStatus solver_status;
    bool attempted;
    bool converged;
    size_t node_count;    /* excludes ground */
    size_t element_count;
    union {
        MnaOperatingPoint dc;
        MnaAcResult ac;
        MnaTransientResult transient;
    } result;
} CopperElectricalAnalysisResult;

CopperElectricalAnalysisRequest copper_electrical_analysis_dc_request(
    const MnaOptions *options);
CopperElectricalAnalysisRequest copper_electrical_analysis_ac_request(
    const MnaOperatingPoint *operating_point, double frequency_hz);
CopperElectricalAnalysisRequest copper_electrical_analysis_transient_request(
    const MnaTransientOptions *options);

CopperElectricalAnalysisStatus copper_electrical_analyze(
    Arena *result_arena, const Circuit *circuit,
    const CopperElectricalAnalysisRequest *request,
    CopperElectricalAnalysisResult *out);

const char *copper_electrical_analysis_mode_name(
    CopperElectricalAnalysisMode mode);
const char *copper_electrical_analysis_status_name(
    CopperElectricalAnalysisStatus status);

#ifdef __cplusplus
}
#endif
#endif
