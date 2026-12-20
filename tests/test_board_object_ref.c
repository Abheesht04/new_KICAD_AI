#ifdef NDEBUG
#undef NDEBUG
#endif
#include "board_object_ref.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    Board board = {0};
    BoardFootprint footprints[1] = {0};
    BoardPad pads[2] = {0};
    BoardTrack tracks[1] = {0};

    board.footprints = footprints;
    board.footprint_count = 1;
    board.pads = pads;
    board.pad_count = 2;
    board.tracks = tracks;
    board.track_count = 1;

    footprints[0].uuid = "fp-001";
    footprints[0].pos = (G2Point){100, 200};
    footprints[0].layer = BOARD_LAYER_F_CU;

    pads[0].footprint = 0;
    pads[0].number = "1";
    pads[0].net = 7;
    pads[0].pos = (G2Point){110, 220};
    pads[0].layers = BOARD_LAYER_BIT(BOARD_LAYER_F_CU);

    pads[1].footprint = 0;
    pads[1].number = "2";

    tracks[0].uuid = "track-001";
    tracks[0].a = (G2Point){0, 0};
    tracks[0].b = (G2Point){1000, 500};
    tracks[0].layer = BOARD_LAYER_F_CU;
    tracks[0].net = 7;

    CopperBoardObjectRef fp = copper_board_ref_footprint(&board, 0);
    CopperBoardObjectRef pad = copper_board_ref_pad(&board, 0);
    CopperBoardObjectRef track = copper_board_ref_track(&board, 0);
    assert(fp.identity_strength == COPPER_BOARD_IDENTITY_UUID);
    assert(pad.identity_strength == COPPER_BOARD_IDENTITY_COMPOSITE);
    assert(track.identity_strength == COPPER_BOARD_IDENTITY_UUID);
    assert(pad.has_net && pad.net_id == 7u);
    assert(pad.has_layer_mask);
    assert(track.has_anchor && track.anchor.x == 500 && track.anchor.y == 250);

    CopperBoardObjectRef pad_again = copper_board_ref_pad(&board, 0);
    assert(copper_board_ref_equal_stable(&pad, &pad_again));
    assert(copper_board_ref_equal_same_snapshot(&pad, &pad_again));

    char key[128];
    assert(copper_board_ref_format_key(&pad, key, sizeof(key)));
    assert(strcmp(key, "pad:parent:fp-001:sub:1") == 0);

    /* Repeated pad numbers in one footprint are not stable composite IDs. */
    pads[1].number = "1";
    CopperBoardObjectRef ambiguous_pad = copper_board_ref_pad(&board, 0);
    assert(ambiguous_pad.identity_strength == COPPER_BOARD_IDENTITY_SNAPSHOT_INDEX);
    assert(!copper_board_ref_equal_stable(&ambiguous_pad, &pad));
    assert(copper_board_ref_equal_same_snapshot(&ambiguous_pad, &pad));

    assert(copper_board_ref_footprint(&board, 9).kind ==
           COPPER_BOARD_OBJECT_INVALID);

    puts("board object reference tests passed");
    return 0;
}
