#ifndef COPPER_WORKBENCH_ROUTE_H
#define COPPER_WORKBENCH_ROUTE_H
/* Bounded exact Pareto search of a caller-provided legal graph. DC current is
 * obtained from an actual operating-point solve, not guessed from net names.
 * Output is a path in that graph, NOT newly generated PCB geometry. */
int wb_route_physics(const char *graph_path, const char *op_deck,
                     const char *branch);
#endif
