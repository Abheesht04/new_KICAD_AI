#ifdef NDEBUG
#undef NDEBUG
#endif
#include "dfm_check.h"
#include "fab_rules.h"
#include "report.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const ReportFinding *find_rule(const CopperReport *report, const char *rule_id) {
    for (size_t i = 0; i < report->count; ++i) {
        const ReportFinding *finding = &report->findings[i];
        if (finding->rule_id && strcmp(finding->rule_id, rule_id) == 0)
            return finding;
    }
    return NULL;
}


static void add_report_status(CopperReport *report, ReportStatus status,
                              const char *reason) {
    ReportFinding finding;
    memset(&finding, 0, sizeof(finding));
    finding.status = status;
    finding.reason_code = reason;
    finding.rule_id = "test.status";
    finding.kind = "test";
    finding.object = "status";
    finding.object_index = SIZE_MAX;
    assert(report_add(report, &finding));
}


static void test_unmodelled_geometry_blocks_not_applicable_classification(void) {
    Arena arena;
    arena_init(&arena, 65536u);
    FabRuleSet rules;
    memset(&rules, 0, sizeof(rules));
    assert(fab_rules_load(COPPER_TEST_SOURCE_DIR "/jlcpcb_rules.rules",
        &arena, "2026-11-21", 90u, &rules) == FAB_OK);
    Board board;
    memset(&board, 0, sizeof(board));
    board.rules.copper_layers = 2u;
    board.rules.board_thickness = 1600000;
    BoardDiag diag;
    memset(&diag, 0, sizeof(diag));
    diag.unmodelled_geometry_records = 1u;
    CopperReport report;
    report_init(&report, &arena, 512u);
    DfmOptions options = {10u, "routed", false, "standard"};
    assert(dfm_check_board(&board, &diag, &rules, &options, &arena, &report) == DFM_OK);
    const ReportFinding *width = find_rule(&report, "trace_min_1oz_2l");
    const ReportFinding *via = find_rule(&report, "via_hole_min");
    const ReportFinding *smd = find_rule(&report, "smd_pad_min");
    assert(width && width->status == REPORT_UNVERIFIED);
    assert(via && via->status == REPORT_UNVERIFIED);
    assert(smd && smd->status == REPORT_UNVERIFIED);
    assert(width->reason_code && strcmp(width->reason_code,
        "MODEL_INCOMPLETE_IMPORTED_GEOMETRY") == 0);
    arena_destroy(&arena);
}

static void test_report_overall_precedence_and_not_applicable(void) {
    Arena arena;
    CopperReport report;
    arena_init(&arena, 65536u);

    report_init(&report, &arena, 8u);
    add_report_status(&report, REPORT_NOT_APPLICABLE, "NO_ELIGIBLE_OBJECTS");
    assert(report_overall(&report) == REPORT_NOT_APPLICABLE);
    arena_destroy(&arena);

    arena_init(&arena, 65536u);
    report_init(&report, &arena, 8u);
    add_report_status(&report, REPORT_PASS, "CHECK_PASSED");
    add_report_status(&report, REPORT_NOT_APPLICABLE, "NO_ELIGIBLE_OBJECTS");
    assert(report_overall(&report) == REPORT_PASS);
    arena_destroy(&arena);

    arena_init(&arena, 65536u);
    report_init(&report, &arena, 8u);
    add_report_status(&report, REPORT_PASS, "CHECK_PASSED");
    add_report_status(&report, REPORT_UNVERIFIED, "ORACLE_NOT_RUN");
    assert(report_overall(&report) == REPORT_UNVERIFIED);
    arena_destroy(&arena);

    arena_init(&arena, 65536u);
    report_init(&report, &arena, 8u);
    add_report_status(&report, REPORT_FAIL, "RULE_VIOLATION");
    add_report_status(&report, REPORT_UNVERIFIED, "ORACLE_NOT_RUN");
    assert(report_overall(&report) == REPORT_FAIL);
    arena_destroy(&arena);

    arena_init(&arena, 65536u);
    report_init(&report, &arena, 8u);
    add_report_status(&report, REPORT_INVALID_INPUT, "INVALID_INPUT");
    add_report_status(&report, REPORT_PASS, "CHECK_PASSED");
    assert(report_overall(&report) == REPORT_INVALID_INPUT);
    arena_destroy(&arena);
}

static void test_empty_object_checks_are_not_applicable_and_json_is_explanatory(void) {
    Arena arena; arena_init(&arena, 65536u);
    FabRuleSet rules; memset(&rules, 0, sizeof(rules));
    assert(fab_rules_load(COPPER_TEST_SOURCE_DIR "/jlcpcb_rules.rules",
        &arena, "2026-11-21", 90u, &rules) == FAB_OK);
    Board empty_board; memset(&empty_board, 0, sizeof(empty_board));
    empty_board.rules.copper_layers = 2u;
    empty_board.rules.board_thickness = 1600000;
    BoardDiag diag; memset(&diag, 0, sizeof(diag));
    CopperReport report; report_init(&report, &arena, 512u);
    DfmOptions options = {10u, "routed", false, "standard"};
    assert(dfm_check_board(&empty_board, &diag, &rules, &options, &arena, &report) == DFM_OK);
    const ReportFinding *width = find_rule(&report, "trace_min_1oz_2l");
    const ReportFinding *via = find_rule(&report, "via_hole_min");
    const ReportFinding *smd = find_rule(&report, "smd_pad_min");
    assert(width && width->status == REPORT_NOT_APPLICABLE);
    assert(via && via->status == REPORT_NOT_APPLICABLE);
    assert(smd && smd->status == REPORT_NOT_APPLICABLE);
    assert(width->reason_code && strcmp(width->reason_code, "NO_ELIGIBLE_OBJECTS") == 0);
    size_t json_length = 0;
    char *json = report_to_json(&report, &json_length);
    assert(json && json_length > 0u);
    assert(strstr(json, "NOT_APPLICABLE") != NULL);
    assert(strstr(json, "\"schema_version\":3") != NULL);
    assert(strstr(json, "NO_ELIGIBLE_OBJECTS") != NULL);
    assert(strstr(json, "CHECK_NOT_IMPLEMENTED") != NULL);
    assert(strstr(json, "\"reason_counts\"") != NULL);
    assert(strstr(json, "\"reason_counts\"") != NULL);
    assert(strstr(json, "\"reason_code\":\"NO_ELIGIBLE_OBJECTS\"") != NULL);
    assert(strstr(json, "\"rule_id\":\"NO_RULE\"") == NULL);
    char text[65536];
    size_t text_length = report_format_text(&report, "fixture.kicad_pcb", text, sizeof(text));
    assert(text_length > 0u && text_length < sizeof(text));
    assert(strstr(text, "REASON COUNTS:") != NULL);
    assert(strstr(text, "NO_ELIGIBLE_OBJECTS:") != NULL);
    free(json);
    arena_destroy(&arena);
}

static void test_custom_pad_stroke_width_is_checked(void) {
    Arena arena;
    arena_init(&arena, 65536u);
    FabRuleSet rules;
    memset(&rules, 0, sizeof(rules));
    assert(fab_rules_load(COPPER_TEST_SOURCE_DIR "/jlcpcb_rules.rules",
        &arena, "2026-11-21", 90u, &rules) == FAB_OK);

    Board board;
    memset(&board, 0, sizeof(board));
    board.rules.copper_layers = 2u;
    board.rules.board_thickness = 1600000;
    BoardPadPrimitive primitive;
    memset(&primitive, 0, sizeof(primitive));
    primitive.geometry_valid = true;
    primitive.shape.kind = G2_SHAPE_CAPSULE;
    primitive.shape.as.capsule = (G2Capsule){
        {0, 0}, {1000000, 0}, 25000};
    BoardPad pad;
    memset(&pad, 0, sizeof(pad));
    pad.shape = BOARD_PAD_CUSTOM;
    pad.custom_geometry_complete = true;
    pad.custom_anchor_shape = BOARD_PAD_RECT;
    pad.custom_primitives = &primitive;
    pad.custom_primitive_count = 1u;
    board.pads = &pad;
    board.pad_count = 1u;

    BoardDiag diag;
    memset(&diag, 0, sizeof(diag));
    CopperReport report;
    report_init(&report, &arena, 512u);
    DfmOptions options = {10u, "routed", false, "standard"};
    assert(dfm_check_board(&board, &diag, &rules, &options,
                           &arena, &report) == DFM_OK);
    const ReportFinding *width = find_rule(&report, "trace_min_1oz_2l");
    assert(width != NULL);
    assert(width->status == REPORT_FAIL);
    assert(width->has_measurement && width->measured_nm == 50000);
    assert(width->limit_nm == 100000);
    arena_destroy(&arena);
}

static void test_clearance_stays_unverified_for_zone_and_custom_pad_geometry(void) {
    Arena arena;
    arena_init(&arena, 131072u);
    FabRuleSet rules;
    memset(&rules, 0, sizeof(rules));
    assert(fab_rules_load(COPPER_TEST_SOURCE_DIR "/jlcpcb_rules.rules",
        &arena, "2026-11-21", 90u, &rules) == FAB_OK);

    Board board;
    memset(&board, 0, sizeof(board));
    board.rules.copper_layers = 2u;
    board.rules.board_thickness = 1600000;
    BoardTrack tracks[2] = {
        {.a = {0, 0}, .b = {10000000, 0}, .width = 200000,
         .layer = BOARD_LAYER_F_CU, .net = 1u},
        {.a = {0, 500000}, .b = {10000000, 500000}, .width = 200000,
         .layer = BOARD_LAYER_F_CU, .net = 2u}};
    board.tracks = tracks;
    board.track_count = 2u;

    static const G2Point zone_vertices[] = {
        {0, 1000000}, {10000000, 1000000},
        {10000000, 2000000}, {0, 2000000}};
    BoardZoneFill fill = {
        .layer = BOARD_LAYER_F_CU,
        .polygon = {.vertices = zone_vertices, .count = 4u},
        .geometry_valid = true};
    BoardZone zone;
    memset(&zone, 0, sizeof(zone));
    zone.net = 1u;
    zone.filled_polygons = &fill;
    zone.filled_polygon_count = 1u;
    board.zones = &zone;
    board.zone_count = 1u;

    BoardDiag diag;
    memset(&diag, 0, sizeof(diag));
    CopperReport report;
    report_init(&report, &arena, 512u);
    DfmOptions options = {10u, "routed", false, "standard"};
    assert(dfm_check_board(&board, &diag, &rules, &options,
                           &arena, &report) == DFM_OK);
    const ReportFinding *clearance = find_rule(&report, "space_min_1oz_2l");
    assert(clearance != NULL);
    assert(clearance->status == REPORT_UNVERIFIED);
    assert(clearance->reason_code != NULL);
    assert(strcmp(clearance->reason_code, "MODEL_INCOMPLETE_ZONE") == 0);

    /* A second, independent run: supported custom primitives still need
     * pad-to-track and pad-to-pad clearance predicates before a PASS. */
    arena_destroy(&arena);
    arena_init(&arena, 131072u);
    memset(&rules, 0, sizeof(rules));
    assert(fab_rules_load(COPPER_TEST_SOURCE_DIR "/jlcpcb_rules.rules",
        &arena, "2026-11-21", 90u, &rules) == FAB_OK);
    memset(&board, 0, sizeof(board));
    board.rules.copper_layers = 2u;
    board.rules.board_thickness = 1600000;
    board.tracks = tracks;
    board.track_count = 2u;
    BoardPadPrimitive primitive;
    memset(&primitive, 0, sizeof(primitive));
    primitive.geometry_valid = true;
    primitive.shape.kind = G2_SHAPE_CAPSULE;
    primitive.shape.as.capsule = (G2Capsule){
        {5000000, 300000}, {5500000, 300000}, 100000};
    BoardPad custom_pad;
    memset(&custom_pad, 0, sizeof(custom_pad));
    custom_pad.shape = BOARD_PAD_CUSTOM;
    custom_pad.custom_anchor_shape = BOARD_PAD_RECT;
    custom_pad.custom_geometry_complete = true;
    custom_pad.custom_primitives = &primitive;
    custom_pad.custom_primitive_count = 1u;
    board.pads = &custom_pad;
    board.pad_count = 1u;
    memset(&diag, 0, sizeof(diag));
    report_init(&report, &arena, 512u);
    assert(dfm_check_board(&board, &diag, &rules, &options,
                           &arena, &report) == DFM_OK);
    clearance = find_rule(&report, "space_min_1oz_2l");
    assert(clearance != NULL);
    assert(clearance->status == REPORT_UNVERIFIED);
    assert(clearance->reason_code != NULL);
    assert(strcmp(clearance->reason_code,
                  "MODEL_INCOMPLETE_CLEARANCE_OBJECTS") == 0);
    arena_destroy(&arena);
}

static void test_different_net_pad_spacing(void) {
    Arena a; arena_init(&a,65536u);
    FabRuleSet rules={0};
    assert(fab_rules_load(COPPER_TEST_SOURCE_DIR "/jlcpcb_rules.rules", &a,"2026-11-21",90u,&rules)==FAB_OK);
    Board b={0}; BoardDiag d={0};
    BoardNet nets[2]={{1u,"A"},{2u,"B"}};
    BoardPad pads[2]={0}; BoardTrack track={0};
    for(size_t i=0;i<2;++i){pads[i].type=BOARD_PAD_SMD;pads[i].shape=BOARD_PAD_CIRCLE;
      pads[i].size=(G2Point){600000,600000};pads[i].layers=BOARD_LAYER_BIT(BOARD_LAYER_F_CU);
      pads[i].rotation_exact=true;pads[i].net=(uint32_t)(i+1);}
    pads[1].pos.x=700000;
    track.a=(G2Point){-500000,450000};track.b=(G2Point){500000,450000};track.width=200000;track.layer=BOARD_LAYER_F_CU;track.net=2;
    b.nets=nets;b.net_count=2;b.pads=pads;b.pad_count=2;b.tracks=&track;b.track_count=1;
    b.rules.copper_layers=2;b.rules.board_thickness=1600000;
    DfmOptions o={10u,"routed",false,"standard"};CopperReport r;
    report_init(&r,&a,512u);assert(dfm_check_board(&b,&d,&rules,&o,&a,&r)==DFM_OK);
    assert(find_rule(&r,"smd_pad_pad")&&find_rule(&r,"smd_pad_pad")->status==REPORT_FAIL);
    assert(find_rule(&r,"pad_track")&&find_rule(&r,"pad_track")->status==REPORT_FAIL);
    pads[1].pos.x=1500000;track.a.y=track.b.y=1500000;
    report_init(&r,&a,512u);assert(dfm_check_board(&b,&d,&rules,&o,&a,&r)==DFM_OK);
    assert(find_rule(&r,"smd_pad_pad")&&find_rule(&r,"smd_pad_pad")->status==REPORT_PASS);
    assert(find_rule(&r,"pad_track")&&find_rule(&r,"pad_track")->status==REPORT_PASS);
    arena_destroy(&a);
}

int main(void) {
    test_different_net_pad_spacing();
    test_report_overall_precedence_and_not_applicable();
    test_empty_object_checks_are_not_applicable_and_json_is_explanatory();
    test_custom_pad_stroke_width_is_checked();
    test_clearance_stays_unverified_for_zone_and_custom_pad_geometry();
    test_unmodelled_geometry_blocks_not_applicable_classification();
    Arena arena;
    arena_init(&arena, 65536u);
    FabRuleSet rules;
    memset(&rules, 0, sizeof(rules));
    assert(fab_rules_load(COPPER_TEST_SOURCE_DIR "/jlcpcb_rules.rules",
                          &arena, "2026-11-21", 90u, &rules) == FAB_OK);

    Board board;
    memset(&board, 0, sizeof(board));
    BoardNet nets[2] = {{1u, "VCC"}, {2u, "GND"}};
    board.nets = nets;
    board.net_count = 2u;
    BoardTrack tracks[2];
    memset(tracks, 0, sizeof(tracks));
    tracks[0] = (BoardTrack){
        .a = {0, 0}, .b = {10000000, 0}, .width = 50000,
        .layer = BOARD_LAYER_F_CU, .net = 1u
    };
    tracks[1] = (BoardTrack){
        .a = {0, 149000}, .b = {10000000, 149000}, .width = 50000,
        .layer = BOARD_LAYER_F_CU, .net = 2u
    };
    board.tracks = tracks;
    board.track_count = 2u;

    BoardDiag diag;
    memset(&diag, 0, sizeof(diag));
    CopperReport report;
    report_init(&report, &arena, 512u);
    assert(report.findings != NULL);
    DfmOptions options = {10u, "routed", false, "standard"};
    assert(dfm_check_board(&board, &diag, &rules, &options, &arena, &report) == DFM_OK);

    const ReportFinding *width = find_rule(&report, "trace_min_1oz_2l");
    assert(width != NULL);
    assert(width->status == REPORT_FAIL);
    assert(width->has_measurement && width->measured_nm == 50000);
    assert(width->limit_nm == 100000);
    assert(width->has_location);
    assert(width->layer != NULL && strcmp(width->layer, "F.Cu") == 0);
    assert(width->net_a != NULL && strcmp(width->net_a, "VCC") == 0);

    const ReportFinding *clearance = find_rule(&report, "space_min_1oz_2l");
    assert(clearance != NULL);
    assert(clearance->status == REPORT_FAIL);
    assert(clearance->layer != NULL && strcmp(clearance->layer, "F.Cu") == 0);
    assert(clearance->net_a != NULL && strcmp(clearance->net_a, "VCC") == 0);
    assert(clearance->net_b != NULL && strcmp(clearance->net_b, "GND") == 0);
    size_t json_length = 0u;
    char *json = report_to_json(&report, &json_length);
    assert(json != NULL && json_length > 0u);
    assert(strstr(json, "\"schema_version\":3") != NULL);
    assert(strstr(json, "\"has_location\":true") != NULL);
    assert(strstr(json, "\"layer\":\"F.Cu\"") != NULL);
    assert(strstr(json, "\"net_a\":\"VCC\"") != NULL);
    assert(strstr(json, "\"net_b\":\"GND\"") != NULL);
    free(json);
    assert(report_overall(&report) == REPORT_FAIL);

    arena_destroy(&arena);
    puts("Copper DFM tests: PASS");
    return 0;
}
