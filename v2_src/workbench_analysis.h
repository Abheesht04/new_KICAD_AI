#ifndef COPPER_WORKBENCH_ANALYSIS_H
#define COPPER_WORKBENCH_ANALYSIS_H
/* Compare AC node-to-node response, not merely node magnitudes. */
int wb_op(const char *deck, const char *csv);
int wb_ac(const char *deck, const char *input_pos, const char *input_neg,
          const char *output_pos, const char *output_neg, const char *csv);
int wb_oracle_report(const char *kind, const char *path);
/* Evaluate supplied series path alternatives under actual branch current and
 * explicit return-path inductance. No geometry or route creation implied. */
int wb_path_compare(const char *path);
#endif
