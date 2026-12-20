#include "arena.h"
#include "json_extractor.h"

#include <stddef.h>
#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size == 0u || size > (1024u * 1024u)) return 0;
    Arena arena;
    arena_init(&arena, 4096u);
    CopperJsonDocument document;
    CopperJsonError error;
    (void)copper_json_parse(&arena, (const char *)data, size,
                            &document, &error);
    arena_destroy(&arena);
    return 0;
}
