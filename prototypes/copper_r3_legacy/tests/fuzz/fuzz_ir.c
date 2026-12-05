#include "IR.h"
#include "arena.h"

#include <stddef.h>
#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size == 0u || size > (1024u * 1024u)) return 0;
    Arena arena;
    arena_init(&arena, 4096u);
    IRError error;
    IRNode *root = ir_parse(&arena, (const char *)data, size, &error);
    if (root) (void)ir_validate_tree(root, &error);
    arena_destroy(&arena);
    return 0;
}
