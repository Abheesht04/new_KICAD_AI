#ifndef COPPER_WORKBENCH_CLI_H
#define COPPER_WORKBENCH_CLI_H
/* Return -1 for an unhandled legacy command; otherwise process exit status. */
int copper_workbench_dispatch(int argc, char **argv);
#endif
