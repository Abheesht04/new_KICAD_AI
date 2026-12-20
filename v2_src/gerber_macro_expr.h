#ifndef COPPER_GERBER_MACRO_EXPR_H
#define COPPER_GERBER_MACRO_EXPR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GERBER_MACRO_SCALE INT64_C(1000000000000)
#define GERBER_MACRO_MAX_VARIABLES 100u

typedef enum GerberMacroExprStatus {
    GERBER_MACRO_EXPR_OK = 0,
    GERBER_MACRO_EXPR_INEXACT,
    GERBER_MACRO_EXPR_ERR_ARGUMENT,
    GERBER_MACRO_EXPR_ERR_SYNTAX,
    GERBER_MACRO_EXPR_ERR_UNDEFINED_VARIABLE,
    GERBER_MACRO_EXPR_ERR_DIV_ZERO,
    GERBER_MACRO_EXPR_ERR_RANGE
} GerberMacroExprStatus;

typedef struct GerberMacroValue {
    /* Signed fixed decimal value: actual = scaled / GERBER_MACRO_SCALE. */
    int64_t scaled;
    /* False when multiplication/division discarded a non-zero remainder. */
    bool exact;
} GerberMacroValue;

typedef struct GerberMacroEnvironment {
    GerberMacroValue variables[GERBER_MACRO_MAX_VARIABLES];
    bool defined[GERBER_MACRO_MAX_VARIABLES];
} GerberMacroEnvironment;

void gerber_macro_environment_init(GerberMacroEnvironment *environment);
GerberMacroExprStatus gerber_macro_eval_expression(
    const char *text, size_t length,
    const GerberMacroEnvironment *environment,
    GerberMacroValue *out_value, size_t *error_offset);
GerberMacroExprStatus gerber_macro_define_variable(
    GerberMacroEnvironment *environment, unsigned variable_index,
    const char *expression, size_t expression_length,
    size_t *error_offset);
const char *gerber_macro_expr_status_name(GerberMacroExprStatus status);

#ifdef __cplusplus
}
#endif
#endif
