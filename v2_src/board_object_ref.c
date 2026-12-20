#include "board_object_ref.h"

#include <stdio.h>
#include <string.h>

static CopperBoardObjectRef ref_empty(void) {
  CopperBoardObjectRef ref = {0};
  ref.source_index = BOARD_NO_INDEX;
  ref.sub_index = BOARD_NO_INDEX;
  return ref;
}

static bool text_present(const char *text) {
  return text != NULL && text[0] != '\0';
}

static CopperBoardObjectRef ref_indexed(CopperBoardObjectKind kind,
                                        uint32_t index) {
  CopperBoardObjectRef ref = ref_empty();
  ref.kind = kind;
  ref.identity_strength = COPPER_BOARD_IDENTITY_SNAPSHOT_INDEX;
  ref.source_index = index;
  return ref;
}

static void ref_set_net(CopperBoardObjectRef *ref, uint32_t net_id) {
  ref->net_id = net_id;
  ref->has_net = net_id != 0u;
}

static void ref_set_layer(CopperBoardObjectRef *ref, BoardLayer layer) {
  ref->layer = layer;
  ref->has_layer = layer >= 0 && layer < BOARD_LAYER_COUNT;
  if (ref->has_layer) {
    ref->layer_mask = BOARD_LAYER_BIT(layer);
    ref->has_layer_mask = true;
  }
}

static bool pad_number_is_unique(const Board *board, uint32_t index) {
  const BoardPad *pad = &board->pads[index];
  if (!text_present(pad->number))
    return false;
  for (size_t i = 0; i < board->pad_count; ++i) {
    if (i == (size_t)index)
      continue;
    const BoardPad *other = &board->pads[i];
    if (other->footprint == pad->footprint && text_present(other->number) &&
        strcmp(other->number, pad->number) == 0) {
      return false;
    }
  }
  return true;
}

static G2Point midpoint(G2Point a, G2Point b) {
  G2Point p;
  p.x = a.x + (b.x - a.x) / 2;
  p.y = a.y + (b.y - a.y) / 2;
  return p;
}

CopperBoardObjectRef copper_board_ref_footprint(const Board *board,
                                                uint32_t index) {
  if (!board || !board->footprints || index >= board->footprint_count)
    return ref_empty();
  const BoardFootprint *fp = &board->footprints[index];
  CopperBoardObjectRef ref = ref_indexed(COPPER_BOARD_OBJECT_FOOTPRINT, index);
  ref.uuid = fp->uuid;
  if (text_present(fp->uuid))
    ref.identity_strength = COPPER_BOARD_IDENTITY_UUID;
  ref.anchor = fp->pos;
  ref.has_anchor = true;
  ref_set_layer(&ref, fp->layer);
  return ref;
}

CopperBoardObjectRef copper_board_ref_pad(const Board *board, uint32_t index) {
  if (!board || !board->pads || index >= board->pad_count)
    return ref_empty();
  const BoardPad *pad = &board->pads[index];
  CopperBoardObjectRef ref = ref_indexed(COPPER_BOARD_OBJECT_PAD, index);
  ref.sub_id = pad->number;
  ref.uuid = pad->uuid;
  if (text_present(pad->uuid)) {
    ref.identity_strength = COPPER_BOARD_IDENTITY_UUID;
  }
  if (pad->footprint < board->footprint_count) {
    const BoardFootprint *parent = &board->footprints[pad->footprint];
    ref.parent_uuid = parent->uuid;
    if (ref.identity_strength != COPPER_BOARD_IDENTITY_UUID &&
        text_present(parent->uuid) && pad_number_is_unique(board, index))
      ref.identity_strength = COPPER_BOARD_IDENTITY_COMPOSITE;
  }
  ref.anchor = pad->pos;
  ref.has_anchor = true;
  ref.layer_mask = pad->layers;
  ref.has_layer_mask = pad->layers != 0;
  ref_set_net(&ref, pad->net);
  return ref;
}

CopperBoardObjectRef copper_board_ref_pad_primitive(const Board *board,
                                                    uint32_t pad_index,
                                                    uint32_t primitive_index) {

  if (!board || !board->pads || pad_index >= board->pad_count) {
    return ref_empty();
  }

  const BoardPad *pad = &board->pads[pad_index];

  if (!pad->custom_primitives ||
      primitive_index >= pad->custom_primitive_count) {
    return ref_empty();
  }

  CopperBoardObjectRef ref =
      ref_indexed(COPPER_BOARD_OBJECT_PAD_PRIMITIVE, pad_index);

  ref.sub_index = primitive_index;
  ref.sub_id = pad->number;

  if (pad->footprint < board->footprint_count) {
    const BoardFootprint *parent = &board->footprints[pad->footprint];

    ref.parent_uuid = parent->uuid;
  }

  /*
   * Primitive ordering is not guaranteed to be persistent
   * across regenerated board revisions.
   *
   * Therefore, this remains snapshot identity even when
   * the parent footprint has a UUID.
   */

  ref.identity_strength = COPPER_BOARD_IDENTITY_SNAPSHOT_INDEX;

  ref.layer_mask = pad->layers;
  ref.has_layer_mask = pad->layers != 0;

  ref_set_net(&ref, pad->net);

  return ref;
}

CopperBoardObjectRef copper_board_ref_track(const Board *board,
                                            uint32_t index) {
  if (!board || !board->tracks || index >= board->track_count)
    return ref_empty();
  const BoardTrack *track = &board->tracks[index];
  CopperBoardObjectRef ref = ref_indexed(COPPER_BOARD_OBJECT_TRACK, index);
  ref.uuid = track->uuid;
  if (text_present(track->uuid))
    ref.identity_strength = COPPER_BOARD_IDENTITY_UUID;
  ref.anchor = midpoint(track->a, track->b);
  ref.has_anchor = true;
  ref_set_layer(&ref, track->layer);
  ref_set_net(&ref, track->net);
  return ref;
}

CopperBoardObjectRef copper_board_ref_arc_track(const Board *board,
                                                uint32_t index) {
  if (!board || !board->arc_tracks || index >= board->arc_track_count)
    return ref_empty();
  const BoardArcTrack *arc = &board->arc_tracks[index];
  CopperBoardObjectRef ref = ref_indexed(COPPER_BOARD_OBJECT_ARC_TRACK, index);
  ref.uuid = arc->uuid;
  if (text_present(arc->uuid))
    ref.identity_strength = COPPER_BOARD_IDENTITY_UUID;
  ref.anchor = arc->mid;
  ref.has_anchor = true;
  ref_set_layer(&ref, arc->layer);
  ref_set_net(&ref, arc->net);
  return ref;
}

CopperBoardObjectRef copper_board_ref_via(const Board *board, uint32_t index) {
  if (!board || !board->vias || index >= board->via_count)
    return ref_empty();
  const BoardVia *via = &board->vias[index];
  CopperBoardObjectRef ref = ref_indexed(COPPER_BOARD_OBJECT_VIA, index);
  ref.uuid = via->uuid;
  if (text_present(via->uuid))
    ref.identity_strength = COPPER_BOARD_IDENTITY_UUID;
  ref.anchor = via->pos;
  ref.has_anchor = true;
  ref.layer_from = via->from;
  ref.layer_to = via->to;
  ref.has_layer_span = via->from >= 0 && via->from < BOARD_LAYER_COUNT &&
                       via->to >= 0 && via->to < BOARD_LAYER_COUNT;
  ref_set_net(&ref, via->net);
  return ref;
}

CopperBoardObjectRef copper_board_ref_zone(const Board *board, uint32_t index) {
  if (!board || !board->zones || index >= board->zone_count)
    return ref_empty();
  const BoardZone *zone = &board->zones[index];
  CopperBoardObjectRef ref = ref_indexed(COPPER_BOARD_OBJECT_ZONE, index);
  ref_set_layer(&ref, zone->layer);
  ref_set_net(&ref, zone->net);
  return ref;
}

CopperBoardObjectRef copper_board_ref_zone_fill(const Board *board,
                                                uint32_t zone_index,
                                                uint32_t fill_index) {
  if (!board || !board->zones || zone_index >= board->zone_count ||
      !board->zones[zone_index].filled_polygons ||
      fill_index >= board->zones[zone_index].filled_polygon_count)
    return ref_empty();
  const BoardZoneFill *fill =
      &board->zones[zone_index].filled_polygons[fill_index];
  CopperBoardObjectRef ref =
      ref_indexed(COPPER_BOARD_OBJECT_ZONE_FILL, zone_index);
  ref.sub_index = fill_index;
  ref_set_layer(&ref, fill->layer);
  ref_set_net(&ref, board->zones[zone_index].net);
  return ref;
}

CopperBoardObjectRef copper_board_ref_edge(const Board *board, uint32_t index) {
  if (!board || !board->edges || index >= board->edge_count)
    return ref_empty();
  CopperBoardObjectRef ref = ref_indexed(COPPER_BOARD_OBJECT_EDGE, index);
  ref_set_layer(&ref, BOARD_LAYER_EDGE_CUTS);
  return ref;
}

bool copper_board_ref_equal_stable(const CopperBoardObjectRef *a,
                                   const CopperBoardObjectRef *b) {
  if (!a || !b || a->kind == COPPER_BOARD_OBJECT_INVALID ||
      a->kind != b->kind || a->identity_strength != b->identity_strength)
    return false;
  if (a->identity_strength == COPPER_BOARD_IDENTITY_UUID)
    return text_present(a->uuid) && text_present(b->uuid) &&
           strcmp(a->uuid, b->uuid) == 0;
  if (a->identity_strength == COPPER_BOARD_IDENTITY_COMPOSITE)
    return text_present(a->parent_uuid) && text_present(b->parent_uuid) &&
           text_present(a->sub_id) && text_present(b->sub_id) &&
           strcmp(a->parent_uuid, b->parent_uuid) == 0 &&
           strcmp(a->sub_id, b->sub_id) == 0;
  return false;
}

bool copper_board_ref_equal_same_snapshot(const CopperBoardObjectRef *a,
                                          const CopperBoardObjectRef *b) {
  if (!a || !b || a->kind == COPPER_BOARD_OBJECT_INVALID || a->kind != b->kind)
    return false;
  return a->source_index != BOARD_NO_INDEX &&
         b->source_index != BOARD_NO_INDEX &&
         a->source_index == b->source_index && a->sub_index == b->sub_index;
}

const char *copper_board_object_kind_name(CopperBoardObjectKind kind) {
  switch (kind) {
  case COPPER_BOARD_OBJECT_FOOTPRINT:
    return "footprint";
  case COPPER_BOARD_OBJECT_PAD:
    return "pad";
  case COPPER_BOARD_OBJECT_TRACK:
    return "track";
  case COPPER_BOARD_OBJECT_ARC_TRACK:
    return "arc_track";
  case COPPER_BOARD_OBJECT_VIA:
    return "via";
  case COPPER_BOARD_OBJECT_ZONE:
    return "zone";
  case COPPER_BOARD_OBJECT_ZONE_FILL:
    return "zone_fill";
  case COPPER_BOARD_OBJECT_EDGE:
    return "edge";
  case COPPER_BOARD_OBJECT_PAD_PRIMITIVE:
    return "pad_primitive";

  case COPPER_BOARD_OBJECT_INVALID:
  default:
    return "invalid";
  }
}

bool copper_board_ref_format_key(const CopperBoardObjectRef *ref, char *out,
                                 size_t capacity) {
  if (!ref || !out || capacity == 0 || ref->kind == COPPER_BOARD_OBJECT_INVALID)
    return false;
  int written = -1;
  const char *kind = copper_board_object_kind_name(ref->kind);
  if (ref->identity_strength == COPPER_BOARD_IDENTITY_UUID &&
      text_present(ref->uuid)) {
    written = snprintf(out, capacity, "%s:uuid:%s", kind, ref->uuid);
  } else if (ref->identity_strength == COPPER_BOARD_IDENTITY_COMPOSITE &&
             text_present(ref->parent_uuid) && text_present(ref->sub_id)) {
    written = snprintf(out, capacity, "%s:parent:%s:sub:%s", kind,
                       ref->parent_uuid, ref->sub_id);
  } else if (ref->source_index != BOARD_NO_INDEX &&
             ref->sub_index != BOARD_NO_INDEX) {
    written = snprintf(out, capacity, "%s:index:%u:sub:%u", kind,
                       ref->source_index, ref->sub_index);
  } else if (ref->source_index != BOARD_NO_INDEX) {
    written = snprintf(out, capacity, "%s:index:%u", kind, ref->source_index);
  }
  return written >= 0 && (size_t)written < capacity;
}
