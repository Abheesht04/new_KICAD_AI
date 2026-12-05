#ifndef COPPER_G2_CONTACT_H
#define COPPER_G2_CONTACT_H

#include "g2_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Exact rational coordinate in nanometres:
 * value = whole_nm + numerator / denominator.
 * whole_nm is floor(value), 0 <= numerator < denominator.
 * Integer coordinates use numerator=0 and denominator=1.
 */
typedef struct G2RationalCoord {
    G2Nm whole_nm;
    uint64_t numerator;
    uint64_t denominator;
} G2RationalCoord;

typedef struct G2RationalPoint {
    G2RationalCoord x;
    G2RationalCoord y;
} G2RationalPoint;

typedef struct G2RationalParam {
    uint64_t numerator;
    uint64_t denominator;
} G2RationalParam;

typedef enum G2SegmentContactKind {
    G2_SEGMENT_CONTACT_NONE = 0,
    G2_SEGMENT_CONTACT_POINT,
    G2_SEGMENT_CONTACT_OVERLAP
} G2SegmentContactKind;

typedef struct G2SegmentContact {
    G2SegmentContactKind kind;

    /* Valid when kind == POINT. */
    G2RationalPoint point;
    G2RationalParam t_ab;
    G2RationalParam t_cd;

    /* Valid when kind == OVERLAP. Endpoints are integer source vertices. */
    G2Point overlap_start;
    G2Point overlap_end;
} G2SegmentContact;

/* Exact centreline contact locus. Does not infer stroke-width contact.
 * Collinear positive-length overlap is reported as OVERLAP rather than POINT.
 */
G2Status g2_segment_contact(G2Point a, G2Point b, G2Point c, G2Point d,
                            G2SegmentContact *out_contact);

G2Status g2_rational_coord_compare(G2RationalCoord a, G2RationalCoord b,
                                   int *out_comparison);
G2Status g2_rational_point_equal(G2RationalPoint a, G2RationalPoint b,
                                 bool *out_equal);
G2Status g2_rational_param_compare(G2RationalParam a, G2RationalParam b,
                                   int *out_comparison);
G2Status g2_segment_point_at(G2Point a, G2Point b, G2RationalParam t,
                             G2RationalPoint *out_point);

/* Axis-aligned tolerance predicate, matching Copper's existing DRC location
 * tolerance convention (|dx| <= tolerance && |dy| <= tolerance).
 */
G2Status g2_rational_point_within_tolerance(G2RationalPoint point,
                                             G2Point reference,
                                             G2Nm tolerance_nm,
                                             bool *out_within);

#ifdef __cplusplus
}
#endif
#endif
