#ifndef COPPER_BOARD_OBJECT_REF_H
#define COPPER_BOARD_OBJECT_REF_H

#include "board.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperBoardObjectKind {
  COPPER_BOARD_OBJECT_INVALID = 0,
  COPPER_BOARD_OBJECT_FOOTPRINT,
  COPPER_BOARD_OBJECT_PAD,
  COPPER_BOARD_OBJECT_TRACK,
  COPPER_BOARD_OBJECT_ARC_TRACK,
  COPPER_BOARD_OBJECT_VIA,
  COPPER_BOARD_OBJECT_ZONE,
  COPPER_BOARD_OBJECT_ZONE_FILL,
  COPPER_BOARD_OBJECT_EDGE,
  COPPER_BOARD_OBJECT_PAD_PRIMITIVE
} CopperBoardObjectKind;

typedef enum CopperBoardIdentityStrength {
  COPPER_BOARD_IDENTITY_NONE = 0,
  COPPER_BOARD_IDENTITY_SNAPSHOT_INDEX,
  COPPER_BOARD_IDENTITY_COMPOSITE,
  COPPER_BOARD_IDENTITY_UUID
} CopperBoardIdentityStrength;

/* Non-owning identity and physical context for a Board object.
 * All string pointers are borrowed from Board and remain valid for the
 * lifetime of the Board's Arena. Snapshot indices are not cross-revision IDs.
 */
typedef struct CopperBoardObjectRef {
  CopperBoardObjectKind kind;
  CopperBoardIdentityStrength identity_strength;
  const char *uuid;        /* direct UUID when the object has one */
  const char *parent_uuid; /* e.g. the owning footprint for a pad */
  const char *sub_id;      /* e.g. pad number within its footprint */
  uint32_t source_index;   /* index in the corresponding Board array */
  uint32_t sub_index;      /* e.g. zone-fill index; otherwise BOARD_NO_INDEX */
  uint32_t net_id;
  bool has_net;
  BoardLayer layer;
  bool has_layer;
  BoardLayerMask layer_mask;
  bool has_layer_mask;
  BoardLayer layer_from;
  BoardLayer layer_to;
  bool has_layer_span;
  G2Point anchor;
  bool has_anchor;
} CopperBoardObjectRef;

CopperBoardObjectRef copper_board_ref_footprint(const Board *board,
                                                uint32_t index);
CopperBoardObjectRef copper_board_ref_pad(const Board *board, uint32_t index);
CopperBoardObjectRef copper_board_ref_pad_primitive(const Board *board,
                                                    uint32_t pad_index,
                                                    uint32_t primitive_index);
CopperBoardObjectRef copper_board_ref_track(const Board *board, uint32_t index);
CopperBoardObjectRef copper_board_ref_arc_track(const Board *board,
                                                uint32_t index);
CopperBoardObjectRef copper_board_ref_via(const Board *board, uint32_t index);
CopperBoardObjectRef copper_board_ref_zone(const Board *board, uint32_t index);
CopperBoardObjectRef copper_board_ref_zone_fill(const Board *board,
                                                uint32_t zone_index,
                                                uint32_t fill_index);
CopperBoardObjectRef copper_board_ref_edge(const Board *board, uint32_t index);

/* Stable equality is safe across board revisions. It returns false when
 * either reference relies only on a source-array index. */
bool copper_board_ref_equal_stable(const CopperBoardObjectRef *a,
                                   const CopperBoardObjectRef *b);

/* Snapshot equality is only valid when both references came from the same
 * immutable Board instance/revision. */
bool copper_board_ref_equal_same_snapshot(const CopperBoardObjectRef *a,
                                          const CopperBoardObjectRef *b);

/* Deterministic diagnostic key. Snapshot-only keys explicitly say `index`;
 * callers must not treat those as persistent identities. */
bool copper_board_ref_format_key(const CopperBoardObjectRef *ref, char *out,
                                 size_t capacity);
const char *copper_board_object_kind_name(CopperBoardObjectKind kind);

#ifdef __cplusplus
}
#endif
#endif
