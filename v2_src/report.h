#ifndef COPPER_REPORT_H
#define COPPER_REPORT_H
#include "arena.h"
#include "g2_types.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
  REPORT_PASS = 0,
  REPORT_FAIL,
  REPORT_UNVERIFIED,
  REPORT_NOT_APPLICABLE,
  REPORT_INVALID_INPUT
} ReportStatus;

typedef enum {
  REPORT_SEVERITY_INFO = 0,
  REPORT_SEVERITY_WARNING,
  REPORT_SEVERITY_ERROR
} ReportFindingSeverity;
typedef struct {
  ReportStatus status;
  ReportFindingSeverity severity;
  const char *reason_code;
  const char *rule_id;
  const char *kind;
  const char *object;
  size_t object_index;
  G2Point location;
  bool has_location;
  const char *object_uuid_a;
  const char *object_uuid_b;
  const char *layer;
  const char *net_a;
  const char *net_b;
  bool has_measurement;
  G2Nm limit_nm;
  G2Nm measured_nm;
  const char *detail;
  const char *source_url;
  const char *retrieved;
} ReportFinding;
typedef struct {
  ReportFinding *findings;
  size_t count;
  size_t capacity;
  size_t pass_count;
  size_t fail_count;
  size_t unverified_count;
  size_t not_applicable_count;
  size_t invalid_input_count;
  size_t warning_count;
} CopperReport;
void report_init(CopperReport *report, Arena *arena, size_t capacity);
bool report_add(CopperReport *report, const ReportFinding *finding);
ReportStatus report_overall(const CopperReport *report);
const char *report_status_name(ReportStatus status);
size_t report_format_text(const CopperReport *report, const char *board_path,
                          char *out, size_t capacity);
/* malloc-owned deterministic JSON; caller releases with free(). */
char *report_to_json(const CopperReport *report, size_t *out_length);

/* General project/import diagnostics. These are deliberately separate from
 * DFM findings: a parser warning is not a manufacturing-rule result. */
typedef enum {
  DIAG_INFO = 0,
  DIAG_WARNING,
  DIAG_ERROR,
  DIAG_UNVERIFIED
} DiagnosticSeverity;

typedef struct {
  DiagnosticSeverity severity;
  const char *code;
  const char *file;
  const char *object;
  const char *message;
  size_t line;
  size_t column;
  size_t offset;
} CopperDiagnostic;

typedef struct {
  CopperDiagnostic *items;
  size_t count;
  size_t capacity;
  size_t info_count;
  size_t warning_count;
  size_t error_count;
  size_t unverified_count;
} CopperDiagnosticReport;

void diagnostic_report_init(CopperDiagnosticReport *report, Arena *arena,
                            size_t capacity);
bool diagnostic_report_add(CopperDiagnosticReport *report,
                           const CopperDiagnostic *diagnostic);
const char *diagnostic_severity_name(DiagnosticSeverity severity);
/* Returned buffers are malloc-owned and must be released with free(). */
char *diagnostic_report_to_json(const CopperDiagnosticReport *report,
                                size_t *out_length);
char *diagnostic_report_to_text(const CopperDiagnosticReport *report,
                                size_t *out_length);
#endif
