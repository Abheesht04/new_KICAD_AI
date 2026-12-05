#include "gerber_macro_expr.h"

#include "u128.h"

#include <limits.h>
#include <string.h>

typedef struct GerberExprParser {
    const char *text;
    size_t length;
    size_t position;
    const GerberMacroEnvironment *environment;
    bool inexact;
    GerberMacroExprStatus status;
} GerberExprParser;

static uint64_t gerber_macro_abs_i64(int64_t value) {
    return value < 0 ? (uint64_t)(-(value + 1)) + UINT64_C(1)
                     : (uint64_t)value;
}

static bool gerber_macro_signed_from_magnitude(uint64_t magnitude,
                                                bool negative,
                                                int64_t *out) {
    if (!out)
        return false;
    if (negative) {
        if (magnitude > (uint64_t)INT64_MAX + UINT64_C(1))
            return false;
        if (magnitude == (uint64_t)INT64_MAX + UINT64_C(1))
            *out = INT64_MIN;
        else
            *out = -(int64_t)magnitude;
    } else {
        if (magnitude > (uint64_t)INT64_MAX)
            return false;
        *out = (int64_t)magnitude;
    }
    return true;
}

static void gerber_expr_skip_space(GerberExprParser *parser) {
    while (parser->position < parser->length) {
        char c = parser->text[parser->position];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            break;
        ++parser->position;
    }
}

static bool gerber_expr_take(GerberExprParser *parser, char c) {
    gerber_expr_skip_space(parser);
    if (parser->position < parser->length &&
        parser->text[parser->position] == c) {
        ++parser->position;
        return true;
    }
    return false;
}

static GerberMacroExprStatus gerber_expr_parse_expr(
    GerberExprParser *parser, GerberMacroValue *out);

static GerberMacroExprStatus gerber_expr_parse_decimal(
    GerberExprParser *parser, GerberMacroValue *out) {
    gerber_expr_skip_space(parser);
    size_t start = parser->position;
    uint64_t integer = 0u;
    uint64_t fraction = 0u;
    size_t fraction_digits = 0u;
    bool have_integer = false;
    bool have_fraction = false;

    while (parser->position < parser->length) {
        char c = parser->text[parser->position];
        if (c < '0' || c > '9')
            break;
        unsigned digit = (unsigned)(c - '0');
        if (integer > (UINT64_MAX - digit) / UINT64_C(10))
            return GERBER_MACRO_EXPR_ERR_RANGE;
        integer = integer * UINT64_C(10) + digit;
        have_integer = true;
        ++parser->position;
    }

    if (parser->position < parser->length &&
        parser->text[parser->position] == '.') {
        ++parser->position;
        while (parser->position < parser->length) {
            char c = parser->text[parser->position];
            if (c < '0' || c > '9')
                break;
            if (fraction_digits >= 12u)
                return GERBER_MACRO_EXPR_ERR_RANGE;
            fraction = fraction * UINT64_C(10) +
                       (uint64_t)(unsigned)(c - '0');
            ++fraction_digits;
            have_fraction = true;
            ++parser->position;
        }
    }

    if (!have_integer && !have_fraction) {
        parser->position = start;
        return GERBER_MACRO_EXPR_ERR_SYNTAX;
    }

    uint64_t fraction_scale = 1u;
    for (size_t i = fraction_digits; i < 12u; ++i)
        fraction_scale *= UINT64_C(10);

    if (integer > (uint64_t)INT64_MAX /
                      (uint64_t)GERBER_MACRO_SCALE)
        return GERBER_MACRO_EXPR_ERR_RANGE;

    uint64_t scaled_integer =
        integer * (uint64_t)GERBER_MACRO_SCALE;
    if (fraction != 0u &&
        fraction_scale > UINT64_MAX / fraction)
        return GERBER_MACRO_EXPR_ERR_RANGE;
    uint64_t scaled_fraction = fraction * fraction_scale;
    if (scaled_integer > (uint64_t)INT64_MAX - scaled_fraction)
        return GERBER_MACRO_EXPR_ERR_RANGE;

    out->scaled = (int64_t)(scaled_integer + scaled_fraction);
    out->exact = true;
    return GERBER_MACRO_EXPR_OK;
}

static GerberMacroExprStatus gerber_expr_parse_factor(
    GerberExprParser *parser, GerberMacroValue *out) {
    gerber_expr_skip_space(parser);
    if (parser->position >= parser->length)
        return GERBER_MACRO_EXPR_ERR_SYNTAX;

    if (gerber_expr_take(parser, '(')) {
        GerberMacroExprStatus status = gerber_expr_parse_expr(parser, out);
        if (status != GERBER_MACRO_EXPR_OK &&
            status != GERBER_MACRO_EXPR_INEXACT)
            return status;
        if (!gerber_expr_take(parser, ')'))
            return GERBER_MACRO_EXPR_ERR_SYNTAX;
        return status;
    }

    if (parser->text[parser->position] == '$') {
        ++parser->position;
        size_t digits_start = parser->position;
        unsigned index = 0u;
        while (parser->position < parser->length) {
            char c = parser->text[parser->position];
            if (c < '0' || c > '9')
                break;
            unsigned digit = (unsigned)(c - '0');
            if (index > (UINT_MAX - digit) / 10u)
                return GERBER_MACRO_EXPR_ERR_RANGE;
            index = index * 10u + digit;
            ++parser->position;
        }
        if (parser->position == digits_start || index == 0u ||
            index >= GERBER_MACRO_MAX_VARIABLES)
            return GERBER_MACRO_EXPR_ERR_SYNTAX;
        if (!parser->environment ||
            !parser->environment->defined[index])
            return GERBER_MACRO_EXPR_ERR_UNDEFINED_VARIABLE;
        *out = parser->environment->variables[index];
        if (!out->exact)
            parser->inexact = true;
        return GERBER_MACRO_EXPR_OK;
    }

    return gerber_expr_parse_decimal(parser, out);
}

static GerberMacroExprStatus gerber_expr_parse_term(
    GerberExprParser *parser, GerberMacroValue *out) {
    GerberMacroValue value;
    GerberMacroExprStatus status =
        gerber_expr_parse_factor(parser, &value);
    if (status != GERBER_MACRO_EXPR_OK &&
        status != GERBER_MACRO_EXPR_INEXACT)
        return status;

    while (true) {
        gerber_expr_skip_space(parser);
        if (parser->position >= parser->length)
            break;
        char op = parser->text[parser->position];
        if (op != 'x' && op != '/')
            break;
        ++parser->position;

        GerberMacroValue rhs;
        status = gerber_expr_parse_factor(parser, &rhs);
        if (status != GERBER_MACRO_EXPR_OK &&
            status != GERBER_MACRO_EXPR_INEXACT)
            return status;

        bool negative = (value.scaled < 0) != (rhs.scaled < 0);
        U128 numerator = {0u, 0u};
        U128 denominator = {0u, (uint64_t)GERBER_MACRO_SCALE};
        if (op == 'x') {
            numerator = u128_mul(gerber_macro_abs_i64(value.scaled),
                                 gerber_macro_abs_i64(rhs.scaled));
        } else {
            uint64_t divisor = gerber_macro_abs_i64(rhs.scaled);
            if (divisor == 0u)
                return GERBER_MACRO_EXPR_ERR_DIV_ZERO;
            numerator = u128_mul(gerber_macro_abs_i64(value.scaled),
                                 (uint64_t)GERBER_MACRO_SCALE);
            denominator = (U128){0u, divisor};
        }

        U128 quotient = {0u, 0u};
        U128 remainder = {0u, 0u};
        if (!u128_divmod(numerator, denominator, &quotient, &remainder))
            return GERBER_MACRO_EXPR_ERR_RANGE;
        uint64_t magnitude = 0u;
        if (!u128_to_u64(quotient, &magnitude) ||
            !gerber_macro_signed_from_magnitude(
                magnitude, negative, &value.scaled))
            return GERBER_MACRO_EXPR_ERR_RANGE;

        if (remainder.hi != 0u || remainder.lo != 0u ||
            !rhs.exact || !value.exact)
            parser->inexact = true;
        value.exact = remainder.hi == 0u && remainder.lo == 0u &&
                      value.exact && rhs.exact;
    }

    *out = value;
    return GERBER_MACRO_EXPR_OK;
}

static GerberMacroExprStatus gerber_expr_parse_expr(
    GerberExprParser *parser, GerberMacroValue *out) {
    gerber_expr_skip_space(parser);
    bool initial_negative = false;
    if (parser->position < parser->length &&
        (parser->text[parser->position] == '+' ||
         parser->text[parser->position] == '-')) {
        initial_negative = parser->text[parser->position] == '-';
        ++parser->position;
    }

    GerberMacroValue value;
    GerberMacroExprStatus status =
        gerber_expr_parse_term(parser, &value);
    if (status != GERBER_MACRO_EXPR_OK &&
        status != GERBER_MACRO_EXPR_INEXACT)
        return status;

    if (initial_negative) {
        if (value.scaled == INT64_MIN)
            return GERBER_MACRO_EXPR_ERR_RANGE;
        value.scaled = -value.scaled;
    }

    while (true) {
        gerber_expr_skip_space(parser);
        if (parser->position >= parser->length)
            break;
        char op = parser->text[parser->position];
        if (op != '+' && op != '-')
            break;
        ++parser->position;

        GerberMacroValue rhs;
        status = gerber_expr_parse_term(parser, &rhs);
        if (status != GERBER_MACRO_EXPR_OK &&
            status != GERBER_MACRO_EXPR_INEXACT)
            return status;

        if (op == '+') {
            if ((rhs.scaled > 0 && value.scaled > INT64_MAX - rhs.scaled) ||
                (rhs.scaled < 0 && value.scaled < INT64_MIN - rhs.scaled))
                return GERBER_MACRO_EXPR_ERR_RANGE;
            value.scaled += rhs.scaled;
        } else {
            if ((rhs.scaled < 0 && value.scaled > INT64_MAX + rhs.scaled) ||
                (rhs.scaled > 0 && value.scaled < INT64_MIN + rhs.scaled))
                return GERBER_MACRO_EXPR_ERR_RANGE;
            value.scaled -= rhs.scaled;
        }
        value.exact = value.exact && rhs.exact;
    }

    *out = value;
    return GERBER_MACRO_EXPR_OK;
}

void gerber_macro_environment_init(GerberMacroEnvironment *environment) {
    if (environment)
        memset(environment, 0, sizeof(*environment));
}

GerberMacroExprStatus gerber_macro_eval_expression(
    const char *text, size_t length,
    const GerberMacroEnvironment *environment,
    GerberMacroValue *out_value, size_t *error_offset) {
    if (error_offset)
        *error_offset = 0u;
    if (!text || length == 0u || !out_value)
        return GERBER_MACRO_EXPR_ERR_ARGUMENT;

    GerberExprParser parser;
    memset(&parser, 0, sizeof(parser));
    parser.text = text;
    parser.length = length;
    parser.environment = environment;
    parser.status = GERBER_MACRO_EXPR_OK;

    GerberMacroExprStatus status =
        gerber_expr_parse_expr(&parser, out_value);
    if (status != GERBER_MACRO_EXPR_OK) {
        if (error_offset)
            *error_offset = parser.position;
        return status;
    }

    gerber_expr_skip_space(&parser);
    if (parser.position != parser.length) {
        if (error_offset)
            *error_offset = parser.position;
        return GERBER_MACRO_EXPR_ERR_SYNTAX;
    }
    if (!out_value->exact || parser.inexact)
        return GERBER_MACRO_EXPR_INEXACT;
    return GERBER_MACRO_EXPR_OK;
}

GerberMacroExprStatus gerber_macro_define_variable(
    GerberMacroEnvironment *environment, unsigned variable_index,
    const char *expression, size_t expression_length,
    size_t *error_offset) {
    if (!environment || variable_index == 0u ||
        variable_index >= GERBER_MACRO_MAX_VARIABLES)
        return GERBER_MACRO_EXPR_ERR_ARGUMENT;
    GerberMacroValue value;
    GerberMacroExprStatus status = gerber_macro_eval_expression(
        expression, expression_length, environment, &value, error_offset);
    if (status != GERBER_MACRO_EXPR_OK &&
        status != GERBER_MACRO_EXPR_INEXACT)
        return status;
    environment->variables[variable_index] = value;
    environment->defined[variable_index] = true;
    return status;
}

const char *gerber_macro_expr_status_name(GerberMacroExprStatus status) {
    switch (status) {
    case GERBER_MACRO_EXPR_OK: return "OK";
    case GERBER_MACRO_EXPR_INEXACT: return "INEXACT";
    case GERBER_MACRO_EXPR_ERR_ARGUMENT: return "ERR_ARGUMENT";
    case GERBER_MACRO_EXPR_ERR_SYNTAX: return "ERR_SYNTAX";
    case GERBER_MACRO_EXPR_ERR_UNDEFINED_VARIABLE: return "ERR_UNDEFINED_VARIABLE";
    case GERBER_MACRO_EXPR_ERR_DIV_ZERO: return "ERR_DIV_ZERO";
    case GERBER_MACRO_EXPR_ERR_RANGE: return "ERR_RANGE";
    default: return "UNKNOWN";
    }
}
