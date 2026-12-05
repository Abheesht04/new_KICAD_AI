#ifndef COPPER_U128_H
#define COPPER_U128_H

#include <stdint.h>

typedef struct {
    uint64_t hi;
    uint64_t lo;
} U128;

U128 u128_mul(uint64_t a, uint64_t b);
int u128_cmp(U128 a, U128 b);

/* Checked integer operations. Return 1 on success, 0 on overflow/invalid input. */
int u128_add(U128 a, U128 b, U128 *out);
int u128_sub(U128 a, U128 b, U128 *out);
int u128_mul_u64(U128 value, uint64_t multiplier, U128 *out);
int u128_divmod(U128 numerator, U128 denominator, U128 *quotient, U128 *remainder);
int u128_to_u64(U128 value, uint64_t *out);

/* Exact floor(sqrt(value)); the result always fits in uint64_t. */
uint64_t u128_isqrt(U128 value);

#endif /* COPPER_U128_H */
