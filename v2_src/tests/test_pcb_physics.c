#include "pcb_physics.h"
#include "u128.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned failures = 0u;
#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", (message), __LINE__); \
        ++failures; \
    } \
} while (0)

static void test_u128_primitives(void) {
    U128 result;
    CHECK(u128_add((U128){0u, UINT64_MAX}, (U128){0u, 1u}, &result),
          "U128 addition carries from low to high limb");
    CHECK(result.hi == 1u && result.lo == 0u, "U128 addition result is exact");
    CHECK(!u128_add((U128){UINT64_MAX, UINT64_MAX}, (U128){0u, 1u}, &result),
          "U128 addition reports overflow");

    CHECK(u128_sub((U128){1u, 0u}, (U128){0u, 1u}, &result),
          "U128 subtraction borrows across limbs");
    CHECK(result.hi == 0u && result.lo == UINT64_MAX,
          "U128 subtraction result is exact");
    CHECK(!u128_sub((U128){0u, 1u}, (U128){0u, 2u}, &result),
          "U128 subtraction rejects negative result");

    CHECK(u128_mul_u64((U128){1u, 0u}, 2u, &result),
          "U128 multiplication by u64 succeeds");
    CHECK(result.hi == 2u && result.lo == 0u,
          "U128 multiplication by u64 result is exact");
    CHECK(!u128_mul_u64((U128){UINT64_MAX, 0u}, 2u, &result),
          "U128 multiplication by u64 detects overflow");

    U128 quotient, remainder;
    CHECK(u128_divmod((U128){1u, 0u}, (U128){0u, 3u}, &quotient, &remainder),
          "U128 division succeeds for a value above 64 bits");
    CHECK(quotient.hi == 0u && quotient.lo == UINT64_C(6148914691236517205) &&
          remainder.hi == 0u && remainder.lo == 1u,
          "U128 division and remainder are exact");
    CHECK(!u128_divmod((U128){0u, 1u}, (U128){0u, 0u}, &quotient, &remainder),
          "U128 division rejects zero denominator");

    CHECK(u128_isqrt((U128){0u, 0u}) == 0u, "U128 sqrt zero");
    CHECK(u128_isqrt((U128){0u, 81u}) == 9u, "U128 sqrt exact square");
    CHECK(u128_isqrt((U128){0u, 80u}) == 8u, "U128 sqrt floors non-square");
    CHECK(u128_isqrt((U128){1u, 0u}) == UINT64_C(4294967296),
          "U128 sqrt handles an exact 2^64 radicand");
}

static void test_track_resistance_integer_interval(void) {
    CopperPcbPhysicsConfig config;
    copper_pcb_physics_config_init(&config);
    CopperPcbTrackResistance result;
    const G2Point start = {0, 0};
    const G2Point end = {10000000, 0}; /* 10 mm */
    const CopperPcbPhysicsStatus status = copper_pcb_track_resistance(
        start, end, 250000, 35000, &config.material, 20000, &result);
    CHECK(status == COPPER_PCB_PHYSICS_OK, "10 mm straight track calculates");
    CHECK(result.length_lower_nm == 10000000u &&
          result.length_upper_nm == 10000000u,
          "axis-aligned track length is exact");
    CHECK(result.width_nm == 250000u && result.thickness_nm == 35000u,
          "track dimensions remain exact integer nanometres");
    CHECK(result.resistance_lower_pico_ohm == UINT64_C(19702857142) &&
          result.resistance_upper_pico_ohm == UINT64_C(19702857143),
          "resistance interval outward-rounds exact rational result");
    CHECK(result.valid, "successful track result is marked valid");

    CHECK(copper_pcb_track_resistance((G2Point){0, 0}, (G2Point){1, 1},
        1, 1, &config.material, 20000, &result) == COPPER_PCB_PHYSICS_OK,
        "diagonal one-nanometre segment calculates");
    CHECK(result.length_lower_nm == 1u && result.length_upper_nm == 2u,
          "irrational diagonal length uses integer floor/ceil bound");
    CHECK(result.resistance_lower_pico_ohm <= result.resistance_upper_pico_ohm,
          "diagonal resistance interval is ordered");
}

static void test_shared_resistance_contract(void) {
    CopperPcbPhysicsConfig config;
    copper_pcb_physics_config_init(&config);
    uint64_t factor = 0u;
    CHECK(copper_pcb_physics_temperature_factor(
              &config.material, 70000, &factor) == COPPER_PCB_PHYSICS_OK,
          "shared temperature model accepts nominal copper at 70 C");
    CHECK(factor == UINT64_C(1196500000),
          "shared temperature correction matches track resistance model");

    CopperPcbResistanceBounds bounds;
    CHECK(copper_pcb_physics_resistance_bounds(
              &config.material, 20000, UINT64_C(10000000),
              UINT64_C(10000000), UINT64_C(250000), UINT64_C(35000),
              &bounds) == COPPER_PCB_PHYSICS_OK,
          "shared resistance kernel evaluates an explicit conductor section");
    CHECK(bounds.resistance_lower_pico_ohm == UINT64_C(19702857142) &&
          bounds.resistance_upper_pico_ohm == UINT64_C(19702857143),
          "shared resistance kernel preserves outward-rounded track result");

    double ohms = 0.0;
    CHECK(copper_pcb_physics_pico_ohm_to_ohm(UINT64_C(1000000000000),
                                            &ohms) && ohms == 1.0,
          "shared pico-ohm conversion produces SI ohms");
}

static void test_temperature_model_and_invalid_inputs(void) {
    CopperPcbPhysicsConfig config;
    copper_pcb_physics_config_init(&config);
    CopperPcbTrackResistance at_20;
    CopperPcbTrackResistance at_70;
    const G2Point a = {0, 0};
    const G2Point b = {10000000, 0};
    CHECK(copper_pcb_track_resistance(a, b, 250000, 35000,
        &config.material, 20000, &at_20) == COPPER_PCB_PHYSICS_OK,
        "reference temperature calculation succeeds");
    CHECK(copper_pcb_track_resistance(a, b, 250000, 35000,
        &config.material, 70000, &at_70) == COPPER_PCB_PHYSICS_OK,
        "elevated temperature calculation succeeds");
    CHECK(at_70.resistance_lower_pico_ohm > at_20.resistance_lower_pico_ohm,
          "copper resistance increases with temperature in integer model");
    CHECK(at_20.temperature_factor_numerator == UINT64_C(1000000000),
          "reference temperature produces unity factor");
    CHECK(at_70.temperature_factor_numerator == UINT64_C(1196500000),
          "70 C temperature factor is exact in ppm/milli-C units");

    CHECK(copper_pcb_track_resistance(a, b, 0, 35000,
        &config.material, 20000, &at_20) == COPPER_PCB_PHYSICS_ERR_RANGE,
        "zero width is rejected");
    CHECK(copper_pcb_track_resistance(a, b, 250000, 0,
        &config.material, 20000, &at_20) == COPPER_PCB_PHYSICS_ERR_RANGE,
        "zero thickness is rejected");
    CHECK(copper_pcb_track_resistance(a, b, 250000, 35000,
        &config.material, -273150, &at_20) == COPPER_PCB_PHYSICS_ERR_RANGE,
        "absolute zero is rejected");
    CHECK(copper_pcb_track_resistance(a, a, 250000, 35000,
        &config.material, 20000, &at_20) == COPPER_PCB_PHYSICS_ERR_GEOMETRY,
        "zero-length track is rejected");
    CHECK(copper_pcb_track_resistance((G2Point){INT64_MIN, INT64_MIN},
        (G2Point){INT64_MAX, INT64_MAX}, 1, 1, &config.material, 20000,
        &at_20) == COPPER_PCB_PHYSICS_ERR_GEOMETRY,
        "coordinate-difference square overflow is rejected explicitly");
}

static void test_board_track_analysis_and_unverified_coverage(void) {
    BoardNet nets[1];
    memset(nets, 0, sizeof(nets));
    nets[0].id = 1u;
    nets[0].name = "VCC";

    BoardTrack tracks[2];
    memset(tracks, 0, sizeof(tracks));
    tracks[0].a = (G2Point){0, 0};
    tracks[0].b = (G2Point){10000000, 0};
    tracks[0].width = 250000;
    tracks[0].layer = BOARD_LAYER_F_CU;
    tracks[0].net = 1u;
    tracks[1].a = (G2Point){10000000, 0};
    tracks[1].b = (G2Point){20000000, 0};
    tracks[1].width = 200000;
    tracks[1].layer = BOARD_LAYER_IN1_CU;
    tracks[1].net = 1u;

    BoardArcTrack arc;
    BoardVia via;
    BoardZone zone;
    memset(&arc, 0, sizeof(arc));
    memset(&via, 0, sizeof(via));
    memset(&zone, 0, sizeof(zone));

    Board board;
    memset(&board, 0, sizeof(board));
    board.nets = nets;
    board.net_count = 1u;
    board.tracks = tracks;
    board.track_count = 2u;
    board.arc_tracks = &arc;
    board.arc_track_count = 1u;
    board.vias = &via;
    board.via_count = 1u;
    board.zones = &zone;
    board.zone_count = 1u;
    board.pad_count = 4u;

    CopperPcbPhysicsConfig config;
    copper_pcb_physics_config_init(&config);
    config.copper_thickness_nm_by_layer[BOARD_LAYER_F_CU] = 35000;

    Arena arena;
    arena_init(&arena, 4096u);
    CopperPcbPhysicsReport report;
    const CopperPcbPhysicsStatus status = copper_pcb_physics_analyze_board_tracks(
        &board, &arena, &config, &report);
    CHECK(status == COPPER_PCB_PHYSICS_OK, "board segment analysis succeeds");
    CHECK(report.track_count == 2u, "both straight tracks represented");
    CHECK(report.analyzed_track_count == 1u, "only track with supplied thickness analyzed");
    CHECK(report.invalid_track_count == 1u, "missing layer thickness is unverified");
    CHECK(report.arc_track_count_unmodeled == 1u, "arc track is counted as unmodeled");
    CHECK(report.via_count_unmodeled == 1u, "via is counted as unmodeled");
    CHECK(report.zone_count_unmodeled == 1u, "zone is counted as unmodeled");
    CHECK(report.pad_count_present == 4u, "pad count is exposed as coverage context");
    CHECK(report.coverage == COPPER_PCB_PHYSICS_COVERAGE_UNVERIFIED,
          "board-level coverage remains unverified without physical network extraction");
    CHECK(report.tracks[0].valid && report.tracks[0].net_name != NULL &&
          strcmp(report.tracks[0].net_name, "VCC") == 0,
          "track preserves net identity");
    CHECK(!report.tracks[1].valid && report.tracks[1].diagnostic != NULL,
          "missing thickness has explicit diagnostic");

    char text[8192];
    const size_t length = copper_pcb_physics_format_text(
        &report, "demo.kicad_pcb", text, sizeof(text));
    CHECK(length > 0u && length < sizeof(text), "text report fits output buffer");
    CHECK(strstr(text, "Coverage: UNVERIFIED") != NULL,
          "report communicates unverified coverage");
    CHECK(strstr(text, "19702857142..19702857143") != NULL,
          "report includes integer resistance interval");
    CHECK(strstr(text, "not summed") != NULL,
          "report prevents misreading segments as net equivalent");
    arena_destroy(&arena);
}

int main(void) {
    test_u128_primitives();
    test_track_resistance_integer_interval();
    test_shared_resistance_contract();
    test_temperature_model_and_invalid_inputs();
    test_board_track_analysis_and_unverified_coverage();
    if (failures != 0u) {
        fprintf(stderr, "%u PCB physics test(s) failed\n", failures);
        return 1;
    }
    puts("All deterministic PCB physics tests passed");
    return 0;
}
