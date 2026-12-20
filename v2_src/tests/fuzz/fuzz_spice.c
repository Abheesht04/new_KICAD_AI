#include "arena.h"
#include "copper_spice.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size == 0u || size > (1024u * 1024u)) return 0;
    char *text = (char *)malloc(size + 1u);
    if (!text) return 0;
    memcpy(text, data, size);
    text[size] = '\0';
    Arena arena;
    arena_init(&arena, 4096u);
    CspNetlist netlist;
    size_t error_line = 0u;
    (void)csp_parse(&arena, text, &netlist, &error_line);
    arena_destroy(&arena);
    free(text);
    return 0;
}
