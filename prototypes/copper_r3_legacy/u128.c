#include "u128.h"

/* Portable 64x64 -> 128 multiplication using 32-bit limbs. */
U128 u128_mul(uint64_t a, uint64_t b) {
    const uint64_t mask = UINT64_C(0xffffffff);
    const uint64_t a0 = a & mask;
    const uint64_t a1 = a >> 32;
    const uint64_t b0 = b & mask;
    const uint64_t b1 = b >> 32;
    const uint64_t p00 = a0 * b0;
    const uint64_t p01 = a0 * b1;
    const uint64_t p10 = a1 * b0;
    const uint64_t p11 = a1 * b1;
    const uint64_t middle = (p00 >> 32) + (p01 & mask) + (p10 & mask);
    U128 result;
    result.lo = (middle << 32) | (p00 & mask);
    result.hi = p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32);
    return result;
}

int u128_cmp(U128 a, U128 b) {
    if (a.hi != b.hi) return a.hi < b.hi ? -1 : 1;
    if (a.lo != b.lo) return a.lo < b.lo ? -1 : 1;
    return 0;
}

int u128_add(U128 a, U128 b, U128 *out) {
    if (out == 0) return 0;
    out->lo = a.lo + b.lo;
    const uint64_t carry = out->lo < a.lo ? UINT64_C(1) : UINT64_C(0);
    out->hi = a.hi + b.hi;
    if (out->hi < a.hi) return 0;
    const uint64_t before_carry = out->hi;
    out->hi += carry;
    return out->hi >= before_carry;
}

int u128_sub(U128 a, U128 b, U128 *out) {
    if (out == 0 || u128_cmp(a, b) < 0) return 0;
    out->lo = a.lo - b.lo;
    const uint64_t borrow = a.lo < b.lo ? UINT64_C(1) : UINT64_C(0);
    out->hi = a.hi - b.hi - borrow;
    return 1;
}

int u128_mul_u64(U128 value, uint64_t multiplier, U128 *out) {
    if (out == 0) return 0;
    const U128 low_product = u128_mul(value.lo, multiplier);
    const U128 high_product = u128_mul(value.hi, multiplier);
    if (high_product.hi != 0u) return 0;
    if (low_product.hi > UINT64_MAX - high_product.lo) return 0;
    out->lo = low_product.lo;
    out->hi = low_product.hi + high_product.lo;
    return 1;
}

static U128 u128_sub_wrap(U128 a, U128 b) {
    U128 result;
    result.lo = a.lo - b.lo;
    const uint64_t borrow = a.lo < b.lo ? UINT64_C(1) : UINT64_C(0);
    result.hi = a.hi - b.hi - borrow;
    return result;
}

static unsigned u128_get_bit(U128 value, unsigned bit) {
    if (bit < 64u) return (unsigned)((value.lo >> bit) & UINT64_C(1));
    return (unsigned)((value.hi >> (bit - 64u)) & UINT64_C(1));
}

static void u128_set_bit(U128 *value, unsigned bit) {
    if (bit < 64u) value->lo |= UINT64_C(1) << bit;
    else value->hi |= UINT64_C(1) << (bit - 64u);
}

int u128_divmod(U128 numerator, U128 denominator, U128 *quotient, U128 *remainder) {
    if ((denominator.hi == 0u && denominator.lo == 0u) || quotient == 0 || remainder == 0)
        return 0;

    U128 q = {0u, 0u};
    U128 r = {0u, 0u};
    for (unsigned cursor = 128u; cursor > 0u; --cursor) {
        const unsigned bit = cursor - 1u;
        const unsigned carry = (unsigned)(r.hi >> 63);
        r.hi = (r.hi << 1) | (r.lo >> 63);
        r.lo = (r.lo << 1) | (uint64_t)u128_get_bit(numerator, bit);
        if (carry != 0u || u128_cmp(r, denominator) >= 0) {
            /* If carry is set, this wrapped subtraction represents the exact
             * 129-bit (old remainder * 2 + input bit) - denominator. */
            r = u128_sub_wrap(r, denominator);
            u128_set_bit(&q, bit);
        }
    }
    *quotient = q;
    *remainder = r;
    return 1;
}

int u128_to_u64(U128 value, uint64_t *out) {
    if (out == 0 || value.hi != 0u) return 0;
    *out = value.lo;
    return 1;
}

uint64_t u128_isqrt(U128 value) {
    uint64_t low = 0u;
    uint64_t high = UINT64_MAX;
    while (low < high) {
        const uint64_t difference = high - low;
        const uint64_t midpoint = low + (difference >> 1) + (difference & UINT64_C(1));
        const U128 square = u128_mul(midpoint, midpoint);
        if (u128_cmp(square, value) <= 0) low = midpoint;
        else high = midpoint - UINT64_C(1);
    }
    return low;
}
