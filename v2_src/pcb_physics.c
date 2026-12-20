#include "pcb_physics.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define COPPER_DEFAULT_RESISTIVITY_PICO_OHM_M UINT64_C(17240)
#define COPPER_DEFAULT_TEMP_COEFF_PPM_PER_C UINT32_C(3930)
#define COPPER_ABSOLUTE_ZERO_MILLI_C INT32_C(-273150)
#define COPPER_MAX_TEMP_COEFF_PPM_PER_C UINT32_C(100000)

static uint64_t abs_difference_i64(int64_t a, int64_t b) {
    /* Unsigned subtraction is defined modulo 2^64 and represents the exact
     * distance between any two int64_t values, including opposite extremes. */
    return a >= b ? (uint64_t)a - (uint64_t)b
                  : (uint64_t)b - (uint64_t)a;
}

static bool u128_add_assign(U128 *target, U128 value) {
    U128 sum;
    if (target == NULL || !u128_add(*target, value, &sum)) return false;
    *target = sum;
    return true;
}

static bool calculate_length_bounds(G2Point start, G2Point end,
                                    uint64_t *lower_nm, uint64_t *upper_nm) {
    const uint64_t dx = abs_difference_i64(start.x, end.x);
    const uint64_t dy = abs_difference_i64(start.y, end.y);
    if (dx == 0u && dy == 0u) return false;

    const U128 dx_squared = u128_mul(dx, dx);
    const U128 dy_squared = u128_mul(dy, dy);
    U128 squared_length;
    if (!u128_add(dx_squared, dy_squared, &squared_length)) return false;

    const uint64_t floor_length = u128_isqrt(squared_length);
    const U128 floor_squared = u128_mul(floor_length, floor_length);
    *lower_nm = floor_length;
    if (u128_cmp(floor_squared, squared_length) == 0) {
        *upper_nm = floor_length;
    } else {
        if (floor_length == UINT64_MAX) return false;
        *upper_nm = floor_length + UINT64_C(1);
    }
    return true;
}

static bool temperature_factor(const CopperPcbPhysicsMaterial *material,
                               int32_t temperature_milli_c,
                               uint64_t *factor_numerator) {
    if (material == NULL || factor_numerator == NULL ||
        material->resistivity_pico_ohm_m_at_reference == 0u ||
        material->temperature_coefficient_ppm_per_c > COPPER_MAX_TEMP_COEFF_PPM_PER_C ||
        temperature_milli_c <= COPPER_ABSOLUTE_ZERO_MILLI_C ||
        material->reference_temperature_milli_c <= COPPER_ABSOLUTE_ZERO_MILLI_C)
        return false;

    const int64_t delta_milli_c = (int64_t)temperature_milli_c -
                                  (int64_t)material->reference_temperature_milli_c;
    const int64_t correction =
        (int64_t)material->temperature_coefficient_ppm_per_c * delta_milli_c;
    const int64_t factor = (int64_t)COPPER_PCB_TEMPERATURE_FACTOR_DENOMINATOR + correction;
    if (factor <= 0) return false;
    *factor_numerator = (uint64_t)factor;
    return true;
}

CopperPcbPhysicsStatus copper_pcb_physics_temperature_factor(
    const CopperPcbPhysicsMaterial *material, int32_t temperature_milli_c,
    uint64_t *out_factor_numerator) {
    if (material == NULL || out_factor_numerator == NULL)
        return COPPER_PCB_PHYSICS_ERR_ARGUMENT;
    *out_factor_numerator = 0u;
    if (!temperature_factor(material, temperature_milli_c, out_factor_numerator))
        return COPPER_PCB_PHYSICS_ERR_RANGE;
    return COPPER_PCB_PHYSICS_OK;
}

static bool resistance_bounds_pico_ohm(uint64_t rho_pico_ohm_m,
                                      uint64_t length_lower_nm,
                                      uint64_t length_upper_nm,
                                      uint64_t temperature_factor_numerator,
                                      uint64_t width_nm,
                                      uint64_t thickness_nm,
                                      uint64_t *resistance_lower,
                                      uint64_t *resistance_upper) {
    if (rho_pico_ohm_m == 0u || width_nm == 0u || thickness_nm == 0u ||
        temperature_factor_numerator == 0u || resistance_lower == NULL ||
        resistance_upper == NULL) return false;

    const U128 denominator = u128_mul(width_nm, thickness_nm);
    const U128 lower_base = u128_mul(rho_pico_ohm_m, length_lower_nm);
    const U128 upper_base = u128_mul(rho_pico_ohm_m, length_upper_nm);
    U128 lower_numerator;
    U128 upper_numerator;
    if (!u128_mul_u64(lower_base, temperature_factor_numerator, &lower_numerator) ||
        !u128_mul_u64(upper_base, temperature_factor_numerator, &upper_numerator))
        return false;

    U128 lower_q, lower_r, upper_q, upper_r;
    if (!u128_divmod(lower_numerator, denominator, &lower_q, &lower_r) ||
        !u128_divmod(upper_numerator, denominator, &upper_q, &upper_r))
        return false;

    uint64_t lower_value;
    uint64_t upper_value;
    if (!u128_to_u64(lower_q, &lower_value) || !u128_to_u64(upper_q, &upper_value))
        return false;
    if (upper_r.hi != 0u || upper_r.lo != 0u) {
        if (upper_value == UINT64_MAX) return false;
        ++upper_value;
    }
    *resistance_lower = lower_value;
    *resistance_upper = upper_value;
    return true;
}

CopperPcbPhysicsStatus copper_pcb_physics_resistance_bounds(
    const CopperPcbPhysicsMaterial *material, int32_t temperature_milli_c,
    uint64_t length_lower_nm, uint64_t length_upper_nm,
    uint64_t width_nm, uint64_t thickness_nm,
    CopperPcbResistanceBounds *out) {
    if (material == NULL || out == NULL)
        return COPPER_PCB_PHYSICS_ERR_ARGUMENT;
    memset(out, 0, sizeof(*out));
    if (length_lower_nm == 0u || length_upper_nm < length_lower_nm ||
        width_nm == 0u || thickness_nm == 0u || material->name == NULL ||
        material->resistivity_pico_ohm_m_at_reference == 0u ||
        material->temperature_coefficient_ppm_per_c > COPPER_MAX_TEMP_COEFF_PPM_PER_C)
        return COPPER_PCB_PHYSICS_ERR_RANGE;

    uint64_t factor_numerator = 0u;
    CopperPcbPhysicsStatus status = copper_pcb_physics_temperature_factor(
        material, temperature_milli_c, &factor_numerator);
    if (status != COPPER_PCB_PHYSICS_OK)
        return status;

    if (!resistance_bounds_pico_ohm(
            material->resistivity_pico_ohm_m_at_reference,
            length_lower_nm, length_upper_nm, factor_numerator,
            width_nm, thickness_nm,
            &out->resistance_lower_pico_ohm,
            &out->resistance_upper_pico_ohm))
        return COPPER_PCB_PHYSICS_ERR_RANGE;
    out->temperature_factor_numerator = factor_numerator;
    return COPPER_PCB_PHYSICS_OK;
}

void copper_pcb_physics_config_init(CopperPcbPhysicsConfig *config) {
    if (config == NULL) return;
    memset(config, 0, sizeof(*config));
    config->barrel_plating_thickness_nm = 0;
    config->temperature_milli_c = 20000;
    config->material.name = "Copper (nominal)";
    config->material.resistivity_pico_ohm_m_at_reference =
        COPPER_DEFAULT_RESISTIVITY_PICO_OHM_M;
    config->material.temperature_coefficient_ppm_per_c =
        COPPER_DEFAULT_TEMP_COEFF_PPM_PER_C;
    config->material.reference_temperature_milli_c = 20000;
}

CopperPcbPhysicsStatus copper_pcb_track_resistance(
    G2Point start, G2Point end, G2Nm width_nm, G2Nm thickness_nm,
    const CopperPcbPhysicsMaterial *material, int32_t temperature_milli_c,
    CopperPcbTrackResistance *out) {
    if (material == NULL || out == NULL) return COPPER_PCB_PHYSICS_ERR_ARGUMENT;
    memset(out, 0, sizeof(*out));

    if (width_nm <= 0 || thickness_nm <= 0 || material->name == NULL ||
        material->resistivity_pico_ohm_m_at_reference == 0u ||
        material->temperature_coefficient_ppm_per_c > COPPER_MAX_TEMP_COEFF_PPM_PER_C) {
        out->diagnostic = "non-positive dimensions or invalid material constants";
        return COPPER_PCB_PHYSICS_ERR_RANGE;
    }

    uint64_t length_lower_nm = 0u;
    uint64_t length_upper_nm = 0u;
    if (!calculate_length_bounds(start, end, &length_lower_nm, &length_upper_nm)) {
        out->diagnostic = "zero-length segment or coordinate distance exceeds supported U128 range";
        return COPPER_PCB_PHYSICS_ERR_GEOMETRY;
    }

    CopperPcbResistanceBounds resistance;
    CopperPcbPhysicsStatus bounds_status = copper_pcb_physics_resistance_bounds(
        material, temperature_milli_c, length_lower_nm, length_upper_nm,
        (uint64_t)width_nm, (uint64_t)thickness_nm, &resistance);
    if (bounds_status != COPPER_PCB_PHYSICS_OK) {
        out->diagnostic = "temperature/material invalid or resistance interval exceeds supported U128/u64 range";
        return bounds_status;
    }

    out->length_lower_nm = length_lower_nm;
    out->length_upper_nm = length_upper_nm;
    out->width_nm = (uint64_t)width_nm;
    out->thickness_nm = (uint64_t)thickness_nm;
    out->resistivity_pico_ohm_m = material->resistivity_pico_ohm_m_at_reference;
    out->temperature_factor_numerator = resistance.temperature_factor_numerator;
    out->resistance_lower_pico_ohm = resistance.resistance_lower_pico_ohm;
    out->resistance_upper_pico_ohm = resistance.resistance_upper_pico_ohm;
    out->valid = true;
    out->diagnostic = "outward-rounded straight-track DC resistance interval";
    return COPPER_PCB_PHYSICS_OK;
}

CopperPcbPhysicsStatus copper_pcb_barrel_resistance_upper(
    uint64_t length_nm, uint64_t inner_diameter_nm,
    uint64_t plating_thickness_nm, const CopperPcbPhysicsMaterial *material,
    int32_t temperature_milli_c, uint64_t *out_resistance_upper_pico_ohm) {
    if (material == NULL || out_resistance_upper_pico_ohm == NULL)
        return COPPER_PCB_PHYSICS_ERR_ARGUMENT;
    *out_resistance_upper_pico_ohm = 0u;
    if (length_nm == 0u || inner_diameter_nm == 0u ||
        plating_thickness_nm == 0u ||
        plating_thickness_nm >= inner_diameter_nm / 2u ||
        material->name == NULL ||
        material->resistivity_pico_ohm_m_at_reference == 0u ||
        material->temperature_coefficient_ppm_per_c > COPPER_MAX_TEMP_COEFF_PPM_PER_C)
        return COPPER_PCB_PHYSICS_ERR_RANGE;

    /* Circumference >= pi*d >= (333/106)*d. Flooring produces a
     * conservative lower bound on the conducting circumference. */
    U128 circumference_numerator = u128_mul(inner_diameter_nm, UINT64_C(333));
    U128 circumference_q, circumference_r;
    if (!u128_divmod(circumference_numerator,
                     (U128){0u, UINT64_C(106)},
                     &circumference_q, &circumference_r))
        return COPPER_PCB_PHYSICS_ERR_RANGE;
    uint64_t circumference_lower_nm = 0u;
    if (!u128_to_u64(circumference_q, &circumference_lower_nm) ||
        circumference_lower_nm == 0u)
        return COPPER_PCB_PHYSICS_ERR_RANGE;

    CopperPcbResistanceBounds resistance;
    CopperPcbPhysicsStatus bounds_status = copper_pcb_physics_resistance_bounds(
        material, temperature_milli_c, length_nm, length_nm,
        circumference_lower_nm, plating_thickness_nm, &resistance);
    if (bounds_status != COPPER_PCB_PHYSICS_OK)
        return bounds_status;
    *out_resistance_upper_pico_ohm = resistance.resistance_upper_pico_ohm;
    return COPPER_PCB_PHYSICS_OK;
}

CopperPcbPhysicsStatus copper_pcb_physics_analyze_board_tracks(
    const Board *board, Arena *result_arena,
    const CopperPcbPhysicsConfig *config,
    CopperPcbPhysicsReport *out) {
    if (board == NULL || result_arena == NULL || config == NULL || out == NULL ||
        (board->track_count > 0u && board->tracks == NULL) ||
        (board->net_count > 0u && board->nets == NULL))
        return COPPER_PCB_PHYSICS_ERR_ARGUMENT;

    memset(out, 0, sizeof(*out));
    out->config = *config;
    out->track_count = board->track_count;
    out->arc_track_count_unmodeled = board->arc_track_count;
    out->via_count_unmodeled = board->via_count;
    out->zone_count_unmodeled = board->zone_count;
    out->pad_count_present = board->pad_count;
    out->coverage = COPPER_PCB_PHYSICS_COVERAGE_UNVERIFIED;

    if (board->track_count > 0u) {
        out->tracks = (CopperPcbTrackResistance *)arena_alloc_array(
            result_arena, sizeof(*out->tracks), board->track_count);
        if (out->tracks == NULL) return COPPER_PCB_PHYSICS_ERR_MEMORY;
    }

    for (size_t i = 0; i < board->track_count; ++i) {
        const BoardTrack *track = &board->tracks[i];
        CopperPcbTrackResistance *item = &out->tracks[i];
        memset(item, 0, sizeof(*item));
        item->track_index = i;
        item->layer = track->layer;
        item->net_id = track->net;
        const BoardNet *net = board->nets != NULL ? board_net_by_id(board, track->net) : NULL;
        item->net_name = net != NULL ? net->name : NULL;

        if ((unsigned)track->layer >= (unsigned)BOARD_LAYER_COUNT ||
            !board_layer_is_copper(track->layer)) {
            item->diagnostic = "track layer is not a recognized copper layer";
            ++out->invalid_track_count;
            continue;
        }
        const G2Nm thickness_nm = config->copper_thickness_nm_by_layer[track->layer];
        if (thickness_nm <= 0) {
            item->diagnostic = "copper thickness not supplied for this layer";
            ++out->invalid_track_count;
            ++out->layer_thickness_missing_count;
            continue;
        }

        const CopperPcbPhysicsStatus status = copper_pcb_track_resistance(
            track->a, track->b, track->width, thickness_nm,
            &config->material, config->temperature_milli_c, item);
        item->track_index = i;
        item->layer = track->layer;
        item->net_id = track->net;
        item->net_name = net != NULL ? net->name : NULL;
        if (status != COPPER_PCB_PHYSICS_OK) {
            ++out->invalid_track_count;
            continue;
        }

        ++out->analyzed_track_count;
        if (!u128_add_assign(&out->total_length_lower_nm,
                             (U128){0u, item->length_lower_nm}) ||
            !u128_add_assign(&out->total_length_upper_nm,
                             (U128){0u, item->length_upper_nm}))
            return COPPER_PCB_PHYSICS_ERR_RANGE;

        if (!out->has_segment_resistance_range) {
            out->minimum_segment_resistance_lower_pico_ohm =
                item->resistance_lower_pico_ohm;
            out->maximum_segment_resistance_upper_pico_ohm =
                item->resistance_upper_pico_ohm;
            out->has_segment_resistance_range = true;
        } else {
            if (item->resistance_lower_pico_ohm <
                out->minimum_segment_resistance_lower_pico_ohm)
                out->minimum_segment_resistance_lower_pico_ohm =
                    item->resistance_lower_pico_ohm;
            if (item->resistance_upper_pico_ohm >
                out->maximum_segment_resistance_upper_pico_ohm)
                out->maximum_segment_resistance_upper_pico_ohm =
                    item->resistance_upper_pico_ohm;
        }
    }
    return COPPER_PCB_PHYSICS_OK;
}

const char *copper_pcb_physics_status_name(CopperPcbPhysicsStatus status) {
    switch (status) {
        case COPPER_PCB_PHYSICS_OK: return "OK";
        case COPPER_PCB_PHYSICS_ERR_ARGUMENT: return "INVALID_ARGUMENT";
        case COPPER_PCB_PHYSICS_ERR_RANGE: return "OUT_OF_RANGE";
        case COPPER_PCB_PHYSICS_ERR_MEMORY: return "OUT_OF_MEMORY";
        case COPPER_PCB_PHYSICS_ERR_GEOMETRY: return "INVALID_GEOMETRY";
        default: return "UNKNOWN";
    }
}

const char *copper_pcb_physics_coverage_name(CopperPcbPhysicsCoverage coverage) {
    switch (coverage) {
        case COPPER_PCB_PHYSICS_COVERAGE_COMPLETE: return "COMPLETE";
        case COPPER_PCB_PHYSICS_COVERAGE_PARTIAL: return "PARTIAL";
        case COPPER_PCB_PHYSICS_COVERAGE_UNVERIFIED: return "UNVERIFIED";
        default: return "UNKNOWN";
    }
}

static size_t appendf(char *out, size_t capacity, size_t used,
                      const char *format, ...) {
    va_list args;
    int count;
    if (capacity == 0u) return used;
    va_start(args, format);
    if (used < capacity) count = vsnprintf(out + used, capacity - used, format, args);
    else count = vsnprintf(NULL, 0u, format, args);
    va_end(args);
    if (count < 0) return used;
    return used + (size_t)count;
}

static size_t u128_to_decimal(U128 value, char out[40]) {
    char reverse[40];
    size_t count = 0u;
    const U128 ten = {0u, 10u};
    if (value.hi == 0u && value.lo == 0u) {
        out[0] = '0'; out[1] = '\0'; return 1u;
    }
    while (value.hi != 0u || value.lo != 0u) {
        U128 quotient, remainder;
        if (!u128_divmod(value, ten, &quotient, &remainder) || count >= sizeof(reverse)) {
            out[0] = '?'; out[1] = '\0'; return 1u;
        }
        reverse[count++] = (char)('0' + (char)remainder.lo);
        value = quotient;
    }
    for (size_t i = 0u; i < count; ++i) out[i] = reverse[count - i - 1u];
    out[count] = '\0';
    return count;
}

size_t copper_pcb_physics_format_text(
    const CopperPcbPhysicsReport *report, const char *board_path,
    char *out, size_t capacity) {
    if (report == NULL || out == NULL || capacity == 0u) return 0u;
    out[0] = '\0';
    char total_lower[40], total_upper[40];
    (void)u128_to_decimal(report->total_length_lower_nm, total_lower);
    (void)u128_to_decimal(report->total_length_upper_nm, total_upper);

    size_t used = 0u;
    used = appendf(out, capacity, used,
        "COPPER PCB STRAIGHT-TRACK RESISTANCE INTERVAL REPORT\n"
        "Board: %s\nCoverage: %s\nMaterial: %s\n"
        "Reference resistivity: %" PRIu64 " pOhm*m at %" PRId32 " mC\n"
        "Temperature: %" PRId32 " mC\n"
        "Temperature coefficient: %" PRIu32 " ppm/C\n"
        "Temperature factor numerator: per-track; denominator: 1000000000\n\n",
        board_path != NULL ? board_path : "(in-memory board)",
        copper_pcb_physics_coverage_name(report->coverage),
        report->config.material.name != NULL ? report->config.material.name : "(unnamed)",
        report->config.material.resistivity_pico_ohm_m_at_reference,
        report->config.material.reference_temperature_milli_c,
        report->config.temperature_milli_c,
        report->config.material.temperature_coefficient_ppm_per_c);

    used = appendf(out, capacity, used, "Copper thickness inputs by layer:\n");
    for (size_t layer = 0u; layer < BOARD_LAYER_COUNT; ++layer) {
        const G2Nm thickness = report->config.copper_thickness_nm_by_layer[layer];
        if (thickness > 0 && board_layer_is_copper((BoardLayer)layer))
            used = appendf(out, capacity, used, "  %s = %" PRId64 " nm\n",
                           board_layer_name((BoardLayer)layer), (int64_t)thickness);
    }
    used = appendf(out, capacity, used,
        "Straight tracks: %zu  Analyzed: %zu  Invalid/unmodeled: %zu\n"
        "Arc tracks not modeled: %zu\nVias not modeled: %zu\n"
        "Zones not modeled: %zu\nPads present (contact model not implemented): %zu\n"
        "Missing layer thickness values: %zu\n"
        "Total analyzed length interval: [%s, %s] nm\n",
        report->track_count, report->analyzed_track_count,
        report->invalid_track_count, report->arc_track_count_unmodeled,
        report->via_count_unmodeled, report->zone_count_unmodeled,
        report->pad_count_present, report->layer_thickness_missing_count,
        total_lower, total_upper);
    if (report->has_segment_resistance_range) {
        used = appendf(out, capacity, used,
            "Individual segment resistance envelope: [%" PRIu64 ", %" PRIu64 "] pOhm\n",
            report->minimum_segment_resistance_lower_pico_ohm,
            report->maximum_segment_resistance_upper_pico_ohm);
    } else {
        used = appendf(out, capacity, used,
            "Individual segment resistance envelope: unavailable\n");
    }
    used = appendf(out, capacity, used,
        "\nTRACK SEGMENTS\n"
        "Index | Layer | Net ID | Net name | Length lower..upper (nm) | Width (nm) | Thickness (nm) | rho (pOhm*m) | Temperature factor | Resistance lower..upper (pOhm) | Status\n");
    for (size_t i = 0u; i < report->track_count; ++i) {
        const CopperPcbTrackResistance *track = &report->tracks[i];
        if (track->valid) {
            used = appendf(out, capacity, used,
                "%zu | %s | %" PRIu32 " | %s | %" PRIu64 "..%" PRIu64
                " | %" PRIu64 " | %" PRIu64 " | %" PRIu64
                " | %" PRIu64 "/1000000000 | %" PRIu64 "..%" PRIu64 " | ESTIMATE\n",
                track->track_index, board_layer_name(track->layer), track->net_id,
                track->net_name != NULL ? track->net_name : "(unresolved)",
                track->length_lower_nm, track->length_upper_nm, track->width_nm,
                track->thickness_nm, track->resistivity_pico_ohm_m,
                track->temperature_factor_numerator,
                track->resistance_lower_pico_ohm,
                track->resistance_upper_pico_ohm);
        } else {
            used = appendf(out, capacity, used,
                "%zu | %s | %" PRIu32 " | %s | -- | -- | -- | -- | -- | -- | UNVERIFIED: %s\n",
                track->track_index, board_layer_name(track->layer), track->net_id,
                track->net_name != NULL ? track->net_name : "(unresolved)",
                track->diagnostic != NULL ? track->diagnostic : "not modeled");
        }
    }
    used = appendf(out, capacity, used,
        "\nENGINEERING LIMITATIONS\n"
        "- R = rho*L/(w*t) is evaluated using integer/rational arithmetic.\n"
        "- Length and resistance intervals are rounded outward; no compiler-dependent floating-point type is used.\n"
        "- Every straight track is modeled independently; segment resistances are not summed.\n"
        "- No branch currents, voltage drops, power or post-layout MNA are inferred.\n"
        "- Arc tracks, vias, zones, pad/contact resistance and parallel paths are not modeled.\n"
        "- Stackup copper thickness must be explicitly supplied for each analyzed layer.\n"
        "- This estimate is not an electrical or manufacturing sign-off.\n");

    if (used >= capacity) out[capacity - 1u] = '\0';
    return used;
}
