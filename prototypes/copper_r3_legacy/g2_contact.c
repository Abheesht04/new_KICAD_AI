#include "g2_contact.h"

#include <limits.h>
#include <string.h>

static uint64_t g2_contact_abs_i64_u64(int64_t value) {
    return value < 0 ? (uint64_t)(-(value + 1)) + UINT64_C(1)
                     : (uint64_t)value;
}

static uint64_t g2_contact_gcd_u64(uint64_t a, uint64_t b) {
    while (b != 0u) {
        uint64_t remainder = a % b;
        a = b;
        b = remainder;
    }
    return a;
}

static G2Status g2_contact_coord_from_param(G2Nm base, G2Nm delta,
                                           uint64_t t_num, uint64_t t_den,
                                           G2RationalCoord *out) {
    if (!out || t_den == 0u || t_num > t_den)
        return G2_ERR_ARGUMENT;

    U128 product = u128_mul(g2_contact_abs_i64_u64(delta), t_num);
    U128 quotient = {0u, 0u};
    U128 remainder = {0u, 0u};
    U128 denominator = {0u, t_den};
    if (!u128_divmod(product, denominator, &quotient, &remainder))
        return G2_ERR_OVERFLOW;

    uint64_t q = 0u;
    uint64_t r = 0u;
    if (!u128_to_u64(quotient, &q) || !u128_to_u64(remainder, &r))
        return G2_ERR_OVERFLOW;
    if (q > (uint64_t)G2_DELTA_MAX_NM)
        return G2_ERR_RANGE;

    int64_t whole = base;
    if (delta >= 0) {
        if (whole > INT64_MAX - (int64_t)q)
            return G2_ERR_OVERFLOW;
        whole += (int64_t)q;
    } else {
        if (whole < INT64_MIN + (int64_t)q)
            return G2_ERR_OVERFLOW;
        whole -= (int64_t)q;
    }

    /* Convert truncating signed quotient/remainder to canonical floor form. */
    if (delta < 0 && r != 0u) {
        if (whole == INT64_MIN)
            return G2_ERR_OVERFLOW;
        --whole;
        r = t_den - r;
    }

    uint64_t den = r == 0u ? UINT64_C(1) : t_den;
    if (r != 0u) {
        uint64_t gcd = g2_contact_gcd_u64(r, den);
        r /= gcd;
        den /= gcd;
    }

    if (whole < -G2_COORD_MAX_NM || whole > G2_COORD_MAX_NM ||
        (whole == G2_COORD_MAX_NM && r != 0u))
        return G2_ERR_RANGE;

    out->whole_nm = whole;
    out->numerator = r;
    out->denominator = den;
    return G2_OK;
}

static G2Status g2_contact_param_for_integer_point(G2Point a, G2Point b,
                                                    G2Point p,
                                                    G2RationalParam *out) {
    if (!out)
        return G2_ERR_ARGUMENT;
    G2Nm dx = b.x - a.x;
    G2Nm dy = b.y - a.y;
    if (dx == 0 && dy == 0) {
        if (p.x != a.x || p.y != a.y)
            return G2_ERR_INVALID_GEOMETRY;
        out->numerator = 0u;
        out->denominator = 1u;
        return G2_OK;
    }

    G2Nm numerator_signed;
    uint64_t denominator;
    if (g2_contact_abs_i64_u64(dx) >= g2_contact_abs_i64_u64(dy)) {
        numerator_signed = dx >= 0 ? p.x - a.x : a.x - p.x;
        denominator = g2_contact_abs_i64_u64(dx);
    } else {
        numerator_signed = dy >= 0 ? p.y - a.y : a.y - p.y;
        denominator = g2_contact_abs_i64_u64(dy);
    }
    if (numerator_signed < 0 || (uint64_t)numerator_signed > denominator)
        return G2_ERR_INVALID_GEOMETRY;

    uint64_t numerator = (uint64_t)numerator_signed;
    uint64_t gcd = g2_contact_gcd_u64(numerator, denominator);
    if (gcd == 0u)
        return G2_ERR_INVALID_GEOMETRY;
    out->numerator = numerator / gcd;
    out->denominator = denominator / gcd;
    return G2_OK;
}

static G2Status g2_contact_rational_point_from_param(
    G2Point a, G2Point b, uint64_t t_num, uint64_t t_den,
    G2RationalPoint *out) {
    if (!out)
        return G2_ERR_ARGUMENT;
    G2Status status = g2_contact_coord_from_param(
        a.x, b.x - a.x, t_num, t_den, &out->x);
    if (status != G2_OK)
        return status;
    return g2_contact_coord_from_param(
        a.y, b.y - a.y, t_num, t_den, &out->y);
}

G2Status g2_rational_coord_compare(G2RationalCoord a, G2RationalCoord b,
                                   int *out_comparison) {
    if (!out_comparison || a.denominator == 0u || b.denominator == 0u ||
        a.numerator >= a.denominator || b.numerator >= b.denominator)
        return G2_ERR_ARGUMENT;
    if (a.whole_nm < b.whole_nm) {
        *out_comparison = -1;
        return G2_OK;
    }
    if (a.whole_nm > b.whole_nm) {
        *out_comparison = 1;
        return G2_OK;
    }
    U128 left = u128_mul(a.numerator, b.denominator);
    U128 right = u128_mul(b.numerator, a.denominator);
    int comparison = u128_cmp(left, right);
    *out_comparison = comparison < 0 ? -1 : (comparison > 0 ? 1 : 0);
    return G2_OK;
}

G2Status g2_rational_param_compare(G2RationalParam a, G2RationalParam b,
                                   int *out_comparison) {
    if (!out_comparison || a.denominator == 0u || b.denominator == 0u ||
        a.numerator > a.denominator || b.numerator > b.denominator)
        return G2_ERR_ARGUMENT;
    U128 left = u128_mul(a.numerator, b.denominator);
    U128 right = u128_mul(b.numerator, a.denominator);
    int comparison = u128_cmp(left, right);
    *out_comparison = comparison < 0 ? -1 : (comparison > 0 ? 1 : 0);
    return G2_OK;
}

G2Status g2_segment_point_at(G2Point a, G2Point b, G2RationalParam t,
                             G2RationalPoint *out_point) {
    if (!out_point || t.denominator == 0u || t.numerator > t.denominator)
        return G2_ERR_ARGUMENT;
    if (a.x < -G2_COORD_MAX_NM || a.x > G2_COORD_MAX_NM ||
        a.y < -G2_COORD_MAX_NM || a.y > G2_COORD_MAX_NM ||
        b.x < -G2_COORD_MAX_NM || b.x > G2_COORD_MAX_NM ||
        b.y < -G2_COORD_MAX_NM || b.y > G2_COORD_MAX_NM)
        return G2_ERR_RANGE;
    return g2_contact_rational_point_from_param(
        a, b, t.numerator, t.denominator, out_point);
}

G2Status g2_rational_point_equal(G2RationalPoint a, G2RationalPoint b,
                                 bool *out_equal) {
    if (!out_equal)
        return G2_ERR_ARGUMENT;
    int x_comparison = 0;
    int y_comparison = 0;
    G2Status status = g2_rational_coord_compare(a.x, b.x, &x_comparison);
    if (status != G2_OK)
        return status;
    status = g2_rational_coord_compare(a.y, b.y, &y_comparison);
    if (status != G2_OK)
        return status;
    *out_equal = x_comparison == 0 && y_comparison == 0;
    return G2_OK;
}

G2Status g2_rational_point_within_tolerance(G2RationalPoint point,
                                             G2Point reference,
                                             G2Nm tolerance_nm,
                                             bool *out_within) {
    if (!out_within || tolerance_nm < 0)
        return G2_ERR_ARGUMENT;
    if (reference.x < -G2_COORD_MAX_NM || reference.x > G2_COORD_MAX_NM ||
        reference.y < -G2_COORD_MAX_NM || reference.y > G2_COORD_MAX_NM)
        return G2_ERR_RANGE;

    G2Nm x_min, x_max, y_min, y_max;
    if (reference.x < INT64_MIN + tolerance_nm ||
        reference.x > INT64_MAX - tolerance_nm ||
        reference.y < INT64_MIN + tolerance_nm ||
        reference.y > INT64_MAX - tolerance_nm)
        return G2_ERR_OVERFLOW;
    x_min = reference.x - tolerance_nm;
    x_max = reference.x + tolerance_nm;
    y_min = reference.y - tolerance_nm;
    y_max = reference.y + tolerance_nm;

    int cmp_min = 0, cmp_max = 0;
    G2Status status = g2_rational_coord_compare(
        point.x, (G2RationalCoord){x_min, 0u, 1u}, &cmp_min);
    if (status != G2_OK)
        return status;
    status = g2_rational_coord_compare(
        point.x, (G2RationalCoord){x_max, 0u, 1u}, &cmp_max);
    if (status != G2_OK)
        return status;
    if (cmp_min < 0 || cmp_max > 0) {
        *out_within = false;
        return G2_OK;
    }

    status = g2_rational_coord_compare(
        point.y, (G2RationalCoord){y_min, 0u, 1u}, &cmp_min);
    if (status != G2_OK)
        return status;
    status = g2_rational_coord_compare(
        point.y, (G2RationalCoord){y_max, 0u, 1u}, &cmp_max);
    if (status != G2_OK)
        return status;
    *out_within = cmp_min >= 0 && cmp_max <= 0;
    return G2_OK;
}

static G2Status g2_contact_set_integer_point(G2Point p, G2Point a,
                                              G2Point b, G2Point c,
                                              G2Point d,
                                              G2SegmentContact *out) {
    out->kind = G2_SEGMENT_CONTACT_POINT;
    out->point.x = (G2RationalCoord){p.x, 0u, 1u};
    out->point.y = (G2RationalCoord){p.y, 0u, 1u};
    G2Status status = g2_contact_param_for_integer_point(a, b, p,
                                                          &out->t_ab);
    if (status != G2_OK)
        return status;
    return g2_contact_param_for_integer_point(c, d, p, &out->t_cd);
}

G2Status g2_segment_contact(G2Point a, G2Point b, G2Point c, G2Point d,
                            G2SegmentContact *out_contact) {
    if (!out_contact)
        return G2_ERR_ARGUMENT;
    memset(out_contact, 0, sizeof(*out_contact));
    out_contact->kind = G2_SEGMENT_CONTACT_NONE;

    bool intersects = false;
    G2Status status = g2_segment_intersects(a, b, c, d, &intersects);
    if (status != G2_OK || !intersects)
        return status;

    bool ab_point = a.x == b.x && a.y == b.y;
    bool cd_point = c.x == d.x && c.y == d.y;
    if (ab_point)
        return g2_contact_set_integer_point(a, a, b, c, d, out_contact);
    if (cd_point)
        return g2_contact_set_integer_point(c, a, b, c, d, out_contact);

    G2Order o1, o2;
    status = g2_orient2d(a, b, c, &o1);
    if (status != G2_OK)
        return status;
    status = g2_orient2d(a, b, d, &o2);
    if (status != G2_OK)
        return status;

    if (o1 == G2_ORDER_EQUAL && o2 == G2_ORDER_EQUAL) {
        G2Point candidates[4] = {a, b, c, d};
        G2Point common[4];
        size_t common_count = 0u;
        for (size_t i = 0u; i < 4u; ++i) {
            bool on_ab = false;
            bool on_cd = false;
            status = g2_point_on_segment(candidates[i], a, b, &on_ab);
            if (status != G2_OK)
                return status;
            status = g2_point_on_segment(candidates[i], c, d, &on_cd);
            if (status != G2_OK)
                return status;
            if (!on_ab || !on_cd)
                continue;
            bool duplicate = false;
            for (size_t j = 0u; j < common_count; ++j) {
                if (common[j].x == candidates[i].x &&
                    common[j].y == candidates[i].y) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
                common[common_count++] = candidates[i];
        }
        if (common_count == 0u)
            return G2_ERR_INVALID_GEOMETRY;
        if (common_count == 1u)
            return g2_contact_set_integer_point(
                common[0], a, b, c, d, out_contact);

        G2Point first = common[0];
        G2Point last = common[0];
        for (size_t i = 1u; i < common_count; ++i) {
            G2Point p = common[i];
            if (p.x < first.x || (p.x == first.x && p.y < first.y))
                first = p;
            if (p.x > last.x || (p.x == last.x && p.y > last.y))
                last = p;
        }
        if (first.x == last.x && first.y == last.y)
            return g2_contact_set_integer_point(
                first, a, b, c, d, out_contact);
        out_contact->kind = G2_SEGMENT_CONTACT_OVERLAP;
        out_contact->overlap_start = first;
        out_contact->overlap_end = last;
        return G2_OK;
    }

    G2Vector r, s, qmp;
    status = g2_vector_between(a, b, &r);
    if (status != G2_OK)
        return status;
    status = g2_vector_between(c, d, &s);
    if (status != G2_OK)
        return status;
    status = g2_vector_between(a, c, &qmp);
    if (status != G2_OK)
        return status;

    int64_t den_signed = 0;
    int64_t t_signed = 0;
    int64_t u_signed = 0;
    status = g2_vector_cross(r, s, &den_signed);
    if (status != G2_OK)
        return status;
    status = g2_vector_cross(qmp, s, &t_signed);
    if (status != G2_OK)
        return status;
    status = g2_vector_cross(qmp, r, &u_signed);
    if (status != G2_OK)
        return status;
    if (den_signed == 0)
        return G2_ERR_INVALID_GEOMETRY;

    uint64_t den = g2_contact_abs_i64_u64(den_signed);
    if (den_signed < 0) {
        if (t_signed == INT64_MIN || u_signed == INT64_MIN)
            return G2_ERR_OVERFLOW;
        t_signed = -t_signed;
        u_signed = -u_signed;
    }
    if (t_signed < 0 || u_signed < 0 ||
        (uint64_t)t_signed > den || (uint64_t)u_signed > den)
        return G2_ERR_INVALID_GEOMETRY;

    uint64_t t_num = (uint64_t)t_signed;
    uint64_t u_num = (uint64_t)u_signed;
    uint64_t t_gcd = g2_contact_gcd_u64(t_num, den);
    uint64_t u_gcd = g2_contact_gcd_u64(u_num, den);
    if (t_gcd == 0u || u_gcd == 0u)
        return G2_ERR_INVALID_GEOMETRY;

    out_contact->t_ab.numerator = t_num / t_gcd;
    out_contact->t_ab.denominator = den / t_gcd;
    out_contact->t_cd.numerator = u_num / u_gcd;
    out_contact->t_cd.denominator = den / u_gcd;

    status = g2_contact_rational_point_from_param(
        a, b, t_num, den, &out_contact->point);
    if (status != G2_OK)
        return status;
    out_contact->kind = G2_SEGMENT_CONTACT_POINT;
    return G2_OK;
}
