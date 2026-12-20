#ifndef COPPER_WORKBENCH_PASSIVE_H
#define COPPER_WORKBENCH_PASSIVE_H
#include "IR.h"
#include <stddef.h>
/* Adds generic passive component requirements and a review-only RC topology
 * candidate to a workbench requirement draft. It never creates an R3 intent. */
int wb_passive_extract(Arena *arena, IRNode *draft, const char *project,
                       const char *prompt, size_t *group_count);
#endif
