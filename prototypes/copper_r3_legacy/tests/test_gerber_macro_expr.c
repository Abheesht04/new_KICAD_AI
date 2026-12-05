#ifdef NDEBUG
#undef NDEBUG
#endif
#include "gerber_macro_expr.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static GerberMacroValue eval_ok(const char *text,
                                const GerberMacroEnvironment *environment) {
    GerberMacroValue value = {0, false};
    size_t error_offset = 0u;
    GerberMacroExprStatus status = gerber_macro_eval_expression(
        text, strlen(text), environment, &value, &error_offset);
    assert(status == GERBER_MACRO_EXPR_OK);
    return value;
}

static void test_decimal_and_precedence(void) {
    GerberMacroValue value = eval_ok("2+3x4", NULL);
    assert(value.scaled == INT64_C(14000000000000));
    value = eval_ok("(2+3)x4", NULL);
    assert(value.scaled == INT64_C(20000000000000));
    value = eval_ok(".125+1.25", NULL);
    assert(value.scaled == INT64_C(1375000000000));
}

static void test_variables_and_sequential_definitions(void) {
    GerberMacroEnvironment environment;
    gerber_macro_environment_init(&environment);
    assert(gerber_macro_define_variable(&environment, 1u, "2.5", 3u,
                                        NULL) == GERBER_MACRO_EXPR_OK);
    assert(gerber_macro_define_variable(&environment, 2u, "$1x4", 4u,
                                        NULL) == GERBER_MACRO_EXPR_OK);
    GerberMacroValue value = eval_ok("$2-$1", &environment);
    assert(value.scaled == INT64_C(7500000000000));
}

static void test_inexact_division_is_reported(void) {
    GerberMacroValue value = {0, false};
    size_t offset = 0u;
    GerberMacroExprStatus status = gerber_macro_eval_expression(
        "1/3", 3u, NULL, &value, &offset);
    assert(status == GERBER_MACRO_EXPR_INEXACT);
    assert(!value.exact);
}

static void test_undefined_and_division_by_zero(void) {
    GerberMacroValue value = {0, false};
    assert(gerber_macro_eval_expression("$7", 2u, NULL, &value, NULL) ==
           GERBER_MACRO_EXPR_ERR_UNDEFINED_VARIABLE);
    assert(gerber_macro_eval_expression("1/0", 3u, NULL, &value, NULL) ==
           GERBER_MACRO_EXPR_ERR_DIV_ZERO);
}

static void test_syntax_and_overflow(void) {
    GerberMacroValue value = {0, false};
    assert(gerber_macro_eval_expression("(1+2", 4u, NULL, &value, NULL) ==
           GERBER_MACRO_EXPR_ERR_SYNTAX);
    assert(gerber_macro_eval_expression("999999999999999999999", 21u,
                                        NULL, &value, NULL) ==
           GERBER_MACRO_EXPR_ERR_RANGE);
}

int main(void) {
    test_decimal_and_precedence();
    test_variables_and_sequential_definitions();
    test_inexact_division_is_reported();
    test_undefined_and_division_by_zero();
    test_syntax_and_overflow();
    puts("Gerber macro expression tests: PASS");
    return 0;
}
