#ifndef COPPER_WORKBENCH_INTAKE_H
#define COPPER_WORKBENCH_INTAKE_H
/* Converts common natural-language board requests to a reviewable draft.
 * Does not invent parts, topology, pin numbers or approval. */
int wb_intake(const char *project, const char *prompt);
#endif
