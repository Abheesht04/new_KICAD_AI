#ifdef NDEBUG
#undef NDEBUG
#endif
#include "g2_contact.h"
#include <assert.h>
#include <stdio.h>

static void test_fractional_crossing(void) {
    G2SegmentContact c;
    assert(g2_segment_contact((G2Point){0, 0}, (G2Point){6, 6},
                              (G2Point){0, 4}, (G2Point){6, 0}, &c) == G2_OK);
    assert(c.kind == G2_SEGMENT_CONTACT_POINT);
    assert(c.point.x.whole_nm == 2 && c.point.x.numerator == 2 &&
           c.point.x.denominator == 5);
    assert(c.point.y.whole_nm == 2 && c.point.y.numerator == 2 &&
           c.point.y.denominator == 5);
    assert(c.t_ab.numerator == 2 && c.t_ab.denominator == 5);
    assert(c.t_cd.numerator == 2 && c.t_cd.denominator == 5);
}

static void test_integer_crossing_and_endpoint(void) {
    G2SegmentContact c;
    assert(g2_segment_contact((G2Point){0, 0}, (G2Point){10, 10},
                              (G2Point){0, 10}, (G2Point){10, 0}, &c) == G2_OK);
    assert(c.kind == G2_SEGMENT_CONTACT_POINT);
    assert(c.point.x.whole_nm == 5 && c.point.x.numerator == 0 &&
           c.point.x.denominator == 1);
    assert(c.point.y.whole_nm == 5 && c.point.y.numerator == 0 &&
           c.point.y.denominator == 1);
    assert(g2_segment_contact((G2Point){0, 0}, (G2Point){2, 0},
                              (G2Point){2, 0}, (G2Point){2, 2}, &c) == G2_OK);
    assert(c.kind == G2_SEGMENT_CONTACT_POINT);
    assert(c.point.x.whole_nm == 2 && c.point.y.whole_nm == 0);
}

static void test_collinear_overlap_and_disjoint(void) {
    G2SegmentContact c;
    assert(g2_segment_contact((G2Point){0, 0}, (G2Point){10, 0},
                              (G2Point){4, 0}, (G2Point){8, 0}, &c) == G2_OK);
    assert(c.kind == G2_SEGMENT_CONTACT_OVERLAP);
    assert(c.overlap_start.x == 4 && c.overlap_end.x == 8);
    assert(g2_segment_contact((G2Point){0, 0}, (G2Point){2, 0},
                              (G2Point){3, 0}, (G2Point){5, 0}, &c) == G2_OK);
    assert(c.kind == G2_SEGMENT_CONTACT_NONE);
}

static void test_negative_fractional_crossing_and_segment_point(void) {
    G2SegmentContact c;
    assert(g2_segment_contact((G2Point){-6, -6}, (G2Point){0, 0},
                              (G2Point){-6, 0}, (G2Point){0, -4}, &c) == G2_OK);
    assert(c.kind == G2_SEGMENT_CONTACT_POINT);
    assert(c.point.x.whole_nm == -3 && c.point.x.numerator == 3 &&
           c.point.x.denominator == 5);
    assert(c.point.y.whole_nm == -3 && c.point.y.numerator == 3 &&
           c.point.y.denominator == 5);

    G2RationalPoint p;
    assert(g2_segment_point_at((G2Point){0, 0}, (G2Point){10, 20},
                               (G2RationalParam){1, 4}, &p) == G2_OK);
    assert(p.x.whole_nm == 2 && p.x.numerator == 1 && p.x.denominator == 2);
    assert(p.y.whole_nm == 5 && p.y.numerator == 0 && p.y.denominator == 1);
}

static void test_degenerate_segment_contact(void) {
    G2SegmentContact c;
    assert(g2_segment_contact((G2Point){2, 3}, (G2Point){2, 3},
                              (G2Point){0, 3}, (G2Point){4, 3}, &c) == G2_OK);
    assert(c.kind == G2_SEGMENT_CONTACT_POINT);
    assert(c.point.x.whole_nm == 2 && c.point.y.whole_nm == 3);
}

static void test_rational_equality_and_tolerance(void) {
    int comparison = 0;
    bool equal = false;
    bool within = false;
    G2RationalCoord a = {2, 2, 5};
    G2RationalCoord b = {2, 1, 2};
    G2RationalCoord equivalent = {2, 4, 10};
    assert(g2_rational_coord_compare(a, b, &comparison) == G2_OK);
    assert(comparison < 0);
    assert(g2_rational_point_equal((G2RationalPoint){a, a},
                                   (G2RationalPoint){equivalent, equivalent},
                                   &equal) == G2_OK);
    assert(equal);
    assert(g2_rational_point_within_tolerance(
               (G2RationalPoint){a, a}, (G2Point){2, 2}, 1, &within) == G2_OK);
    assert(within);
}

int main(void) {
    test_fractional_crossing();
    test_integer_crossing_and_endpoint();
    test_collinear_overlap_and_disjoint();
    test_negative_fractional_crossing_and_segment_point();
    test_degenerate_segment_contact();
    test_rational_equality_and_tolerance();
    puts("G2 shared contact tests: PASS");
    return 0;
}
