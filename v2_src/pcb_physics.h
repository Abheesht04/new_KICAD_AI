#ifndef COPPER_PCB_PHYSICS_H
#define COPPER_PCB_PHYSICS_H

/*
 * Integer, compiler-independent first-pass PCB conductor resistance model.
 *
 * Geometry is stored in integer nanometres. Material resistivity is stored in
 * pico-ohm-metres. The geometric square-root and all rational resistance
 * arithmetic use U128. A reported resistance is an outward-rounded interval
 * in pico-ohms, not a floating-point point estimate.
 *
 * Straight BoardTrack resistance is evaluated independently. A separate
 * conservative upper-bound helper models simple plated through-hole barrels
 * when the vertical path length and plating thickness are explicit. Neither
 * helper builds a circuit or infers branch currents; unsupported geometry
 * remains UNVERIFIED until the PCB network layer represents it.
 */

#include "arena.h"
#include "board.h"
#include "u128.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperPcbPhysicsStatus {
    COPPER_PCB_PHYSICS_OK = 0,
    COPPER_PCB_PHYSICS_ERR_ARGUMENT = -1,
    COPPER_PCB_PHYSICS_ERR_RANGE = -2,
    COPPER_PCB_PHYSICS_ERR_MEMORY = -3,
    COPPER_PCB_PHYSICS_ERR_GEOMETRY = -4
} CopperPcbPhysicsStatus;

typedef enum CopperPcbPhysicsCoverage {
    COPPER_PCB_PHYSICS_COVERAGE_COMPLETE = 0,
    COPPER_PCB_PHYSICS_COVERAGE_PARTIAL,
    COPPER_PCB_PHYSICS_COVERAGE_UNVERIFIED
} CopperPcbPhysicsCoverage;

typedef struct CopperPcbPhysicsMaterial {
    const char *name;
    uint64_t resistivity_pico_ohm_m_at_reference;
    uint32_t temperature_coefficient_ppm_per_c;
    int32_t reference_temperature_milli_c;
} CopperPcbPhysicsMaterial;

typedef struct CopperPcbPhysicsConfig {
    /* Zero means that the stackup thickness for that layer is unknown. */
    G2Nm copper_thickness_nm_by_layer[BOARD_LAYER_COUNT];
    /* Uniform plating thickness for supported two-layer through-hole barrels.
     * Zero means unknown; multilayer layer-depth geometry is not inferred. */
    G2Nm barrel_plating_thickness_nm;
    int32_t temperature_milli_c;
    CopperPcbPhysicsMaterial material;
} CopperPcbPhysicsConfig;

#define COPPER_PCB_TEMPERATURE_FACTOR_DENOMINATOR UINT64_C(1000000000)

typedef struct CopperPcbResistanceBounds {
    uint64_t temperature_factor_numerator;
    uint64_t resistance_lower_pico_ohm;
    uint64_t resistance_upper_pico_ohm;
} CopperPcbResistanceBounds;

typedef struct CopperPcbTrackResistance {
    size_t track_index;
    BoardLayer layer;
    uint32_t net_id;
    const char *net_name;
    uint64_t length_lower_nm;
    uint64_t length_upper_nm;
    uint64_t width_nm;
    uint64_t thickness_nm;
    uint64_t resistivity_pico_ohm_m;
    uint64_t temperature_factor_numerator; /* denominator is 1,000,000,000 */
    uint64_t resistance_lower_pico_ohm;
    uint64_t resistance_upper_pico_ohm;
    bool valid;
    const char *diagnostic;
} CopperPcbTrackResistance;

typedef struct CopperPcbPhysicsReport {
    CopperPcbTrackResistance *tracks; /* arena-owned */
    size_t track_count;
    size_t analyzed_track_count;
    size_t invalid_track_count;
    size_t arc_track_count_unmodeled;
    size_t via_count_unmodeled;
    size_t zone_count_unmodeled;
    size_t pad_count_present;
    size_t layer_thickness_missing_count;
    U128 total_length_lower_nm;
    U128 total_length_upper_nm;
    uint64_t minimum_segment_resistance_lower_pico_ohm;
    uint64_t maximum_segment_resistance_upper_pico_ohm;
    bool has_segment_resistance_range;
    CopperPcbPhysicsCoverage coverage;
    CopperPcbPhysicsConfig config;
} CopperPcbPhysicsReport;

/* Initializes the nominal copper model at 20 C:
 * rho=17,240 pOhm*m and alpha=3,930 ppm/C. */
void copper_pcb_physics_config_init(CopperPcbPhysicsConfig *config);

/* Shared material validation and exact temperature correction. The factor is
 * returned as an integer numerator over COPPER_PCB_TEMPERATURE_FACTOR_DENOMINATOR. */
CopperPcbPhysicsStatus copper_pcb_physics_temperature_factor(
    const CopperPcbPhysicsMaterial *material, int32_t temperature_milli_c,
    uint64_t *out_factor_numerator);

/* Shared R = rho(T)*L/(w*t) kernel for track pieces and other rectangular
 * conductor sections. Length is supplied as an outward-bounded interval. */
CopperPcbPhysicsStatus copper_pcb_physics_resistance_bounds(
    const CopperPcbPhysicsMaterial *material, int32_t temperature_milli_c,
    uint64_t length_lower_nm, uint64_t length_upper_nm,
    uint64_t width_nm, uint64_t thickness_nm,
    CopperPcbResistanceBounds *out);

/* Convert a pico-ohm value to SI ohms for the MNA circuit model. */
bool copper_pcb_physics_pico_ohm_to_ohm(uint64_t resistance_pico_ohm,
                                        double *out_resistance_ohm);

/* Exact integer/rational calculation for one straight track segment.
 * Length is bounded by floor(sqrt(dx^2+dy^2)) and its ceil; resistance is
 * bounded outward in pico-ohms. No floating point or libm is used. */
CopperPcbPhysicsStatus copper_pcb_track_resistance(
    G2Point start, G2Point end, G2Nm width_nm, G2Nm thickness_nm,
    const CopperPcbPhysicsMaterial *material, int32_t temperature_milli_c,
    CopperPcbTrackResistance *out);

/* Conservative upper resistance bound for a plated barrel. The input length
 * must be an explicitly known vertical copper path length. The calculation
 * uses a lower bound on circumference (pi >= 333/106) and returns pOhm. */
CopperPcbPhysicsStatus copper_pcb_barrel_resistance_upper(
    uint64_t length_nm, uint64_t inner_diameter_nm,
    uint64_t plating_thickness_nm, const CopperPcbPhysicsMaterial *material,
    int32_t temperature_milli_c, uint64_t *out_resistance_upper_pico_ohm);

/* Calculate each straight BoardTrack independently. Thickness must be
 * supplied per copper layer; the function never guesses stackup thickness. */
CopperPcbPhysicsStatus copper_pcb_physics_analyze_board_tracks(
    const Board *board, Arena *result_arena,
    const CopperPcbPhysicsConfig *config,
    CopperPcbPhysicsReport *out);

const char *copper_pcb_physics_status_name(CopperPcbPhysicsStatus status);
const char *copper_pcb_physics_coverage_name(CopperPcbPhysicsCoverage coverage);

/* Returns required byte count excluding NUL. Output is deterministic and
 * contains integer dimensions, temperature factors and pOhm intervals. */
size_t copper_pcb_physics_format_text(
    const CopperPcbPhysicsReport *report, const char *board_path,
    char *out, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif /* COPPER_PCB_PHYSICS_H */
