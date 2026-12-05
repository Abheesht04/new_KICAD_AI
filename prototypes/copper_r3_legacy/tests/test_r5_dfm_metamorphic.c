#ifdef NDEBUG
#undef NDEBUG
#endif
#include "arena.h"
#include "board.h"
#include "dfm_check.h"
#include "fab_rules.h"
#include "report.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    Arena arena;
    FabRuleSet rules;
    CopperReport report;
} DfmRun;

static void make_board(Board *board, BoardTrack tracks[2], BoardNet nets[2]) {
    memset(board, 0, sizeof(*board));
    board->rules.copper_layers = 2u;
    board->rules.board_thickness = 1600000;
    nets[0] = (BoardNet){1u, "VCC"};
    nets[1] = (BoardNet){2u, "GND"};
    board->nets = nets;
    board->net_count = 2u;
    tracks[0] = (BoardTrack){
        .a = {0, 0}, .b = {10000000, 0}, .width = 50000,
        .layer = BOARD_LAYER_F_CU, .net = 1u};
    tracks[1] = (BoardTrack){
        .a = {0, 149000}, .b = {10000000, 149000}, .width = 200000,
        .layer = BOARD_LAYER_F_CU, .net = 2u};
    board->tracks = tracks;
    board->track_count = 2u;
}

static bool run_dfm(const Board *board, DfmRun *run) {
    memset(run, 0, sizeof(*run));
    arena_init(&run->arena, 131072u);
    if (fab_rules_load(COPPER_TEST_SOURCE_DIR "/jlcpcb_rules.rules",
                       &run->arena, "2026-12-04", 90u,
                       &run->rules) != FAB_OK) {
        arena_destroy(&run->arena);
        return false;
    }
    report_init(&run->report, &run->arena, 1024u);
    BoardDiag diag;
    memset(&diag, 0, sizeof(diag));
    DfmOptions options = {10u, "routed", false, "standard"};
    if (dfm_check_board(board, &diag, &run->rules, &options,
                        &run->arena, &run->report) != DFM_OK) {
        arena_destroy(&run->arena);
        return false;
    }
    return true;
}

static bool same_text(const char *a, const char *b) {
    if (a == NULL || b == NULL) return a == b;
    return strcmp(a, b) == 0;
}

static bool same_finding(const ReportFinding *a, const ReportFinding *b) {
    return a->status == b->status &&
           same_text(a->rule_id, b->rule_id) &&
           same_text(a->kind, b->kind) &&
           same_text(a->reason_code, b->reason_code) &&
           same_text(a->object, b->object) &&
           a->has_measurement == b->has_measurement &&
           (!a->has_measurement ||
            (a->measured_nm == b->measured_nm && a->limit_nm == b->limit_nm));
}

static bool same_report_multiset(const CopperReport *a, const CopperReport *b) {
    if (a->count != b->count || a->pass_count != b->pass_count ||
        a->fail_count != b->fail_count ||
        a->unverified_count != b->unverified_count ||
        a->not_applicable_count != b->not_applicable_count ||
        a->invalid_input_count != b->invalid_input_count) return false;
    for (size_t i = 0u; i < a->count; ++i) {
        size_t ac = 0u, bc = 0u;
        for (size_t j = 0u; j < a->count; ++j)
            if (same_finding(&a->findings[i], &a->findings[j])) ++ac;
        for (size_t j = 0u; j < b->count; ++j)
            if (same_finding(&a->findings[i], &b->findings[j])) ++bc;
        if (ac != bc) return false;
    }
    return true;
}

static void translate_rotate_90(BoardTrack *track, G2Nm dx, G2Nm dy) {
    G2Point old_a = track->a;
    G2Point old_b = track->b;
    track->a.x = -old_a.y + dx;
    track->a.y = old_a.x + dy;
    track->b.x = -old_b.y + dx;
    track->b.y = old_b.x + dy;
}

static void test_translation_and_cardinal_rotation_invariance(void) {
    Board base, transformed;
    BoardTrack base_tracks[2], transformed_tracks[2];
    BoardNet base_nets[2], transformed_nets[2];
    make_board(&base, base_tracks, base_nets);
    make_board(&transformed, transformed_tracks, transformed_nets);

    DfmRun baseline, rotated;
    assert(run_dfm(&base, &baseline));
    for (size_t i = 0u; i < transformed.track_count; ++i)
        translate_rotate_90(&transformed_tracks[i], 3000000, -2000000);
    assert(run_dfm(&transformed, &rotated));
    assert(same_report_multiset(&baseline.report, &rotated.report));
    arena_destroy(&rotated.arena);
    arena_destroy(&baseline.arena);
}

static void test_track_order_and_endpoint_reversal_invariance(void) {
    Board base, reordered;
    BoardTrack base_tracks[2], reordered_tracks[2];
    BoardNet base_nets[2], reordered_nets[2];
    make_board(&base, base_tracks, base_nets);
    make_board(&reordered, reordered_tracks, reordered_nets);

    BoardTrack temp = reordered_tracks[0];
    reordered_tracks[0] = reordered_tracks[1];
    reordered_tracks[1] = temp;
    for (size_t i = 0u; i < reordered.track_count; ++i) {
        G2Point point = reordered_tracks[i].a;
        reordered_tracks[i].a = reordered_tracks[i].b;
        reordered_tracks[i].b = point;
    }

    DfmRun baseline, changed;
    assert(run_dfm(&base, &baseline));
    assert(run_dfm(&reordered, &changed));
    assert(same_report_multiset(&baseline.report, &changed.report));
    arena_destroy(&changed.arena);
    arena_destroy(&baseline.arena);
}

int main(void) {
    test_translation_and_cardinal_rotation_invariance();
    test_track_order_and_endpoint_reversal_invariance();
    puts("Copper R5 DFM metamorphic tests: PASS");
    return 0;
}
