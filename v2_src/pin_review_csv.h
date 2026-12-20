
#ifndef COPPER_PIN_REVIEW_CSV_H
#define COPPER_PIN_REVIEW_CSV_H

#include "arena.h"
#include "pin_review.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_PIN_REVIEW_CSV_MAX_ROWS 250000u

typedef enum CopperPinReviewCsvStatus {
  COPPER_PIN_REVIEW_CSV_OK = 0,
  COPPER_PIN_REVIEW_CSV_PARTIAL,
  COPPER_PIN_REVIEW_CSV_ERR_ARGUMENT,
  COPPER_PIN_REVIEW_CSV_ERR_IO,
  COPPER_PIN_REVIEW_CSV_ERR_HASH_MISMATCH,
  COPPER_PIN_REVIEW_CSV_ERR_CSV,
  COPPER_PIN_REVIEW_CSV_ERR_SCHEMA,
  COPPER_PIN_REVIEW_CSV_ERR_MEMORY,
  COPPER_PIN_REVIEW_CSV_ERR_LIMIT
} CopperPinReviewCsvStatus;

typedef enum CopperPinReviewCsvIssueCode {
  COPPER_PIN_REVIEW_CSV_ISSUE_INVALID_UNIT = 0,
  COPPER_PIN_REVIEW_CSV_ISSUE_INVALID_BODY_STYLE,
  COPPER_PIN_REVIEW_CSV_ISSUE_INVALID_NO_CONNECT,
  COPPER_PIN_REVIEW_CSV_ISSUE_NET_NO_CONNECT_CONFLICT,
  COPPER_PIN_REVIEW_CSV_ISSUE_CONNECTIVITY_MISSING_REFERENCE,
  COPPER_PIN_REVIEW_CSV_ISSUE_CONNECTIVITY_MISSING_PIN,
  COPPER_PIN_REVIEW_CSV_ISSUE_UNBOUND_PART_PROFILE
} CopperPinReviewCsvIssueCode;

typedef struct CopperPinReviewCsvIssue {
  size_t source_row;
  CopperPinReviewCsvIssueCode code;
  const char *message;
} CopperPinReviewCsvIssue;

typedef struct CopperPinReviewCsvOptions {
  /*
   * ',', ';' or '\t'.
   * Zero requests deterministic delimiter detection.
   */
  char delimiter;

  /*
   * Optional hash captured during engineering-request intake.
   * If present, the current file must match it.
   */
  const char *expected_sha256;
} CopperPinReviewCsvOptions;

typedef struct CopperPinReviewCsvReport {
  CopperPinReviewBundle bundle;

  const char *source_path;
  const char *source_sha256;

  size_t records_read;
  size_t mapping_proposals_created;
  size_t net_proposals_created;
  size_t unbound_part_profiles;
  size_t ignored_rows;

  CopperPinReviewCsvIssue *issues;
  size_t issue_count;

  bool has_conflicts;
} CopperPinReviewCsvReport;

/*
 * Loads a pinout/connectivity CSV into pending review proposals.
 *
 * Part-level CSV:
 *   package_pin, kicad_symbol_pin, logical_terminal, ...
 *
 * Instance-level CSV:
 *   reference, symbol_pin, net, ...
 *
 * A row can create both a pin-mapping proposal and a net proposal.
 * No proposal is automatically approved.
 *
 * All report strings, arrays and evidence are owned by `arena`.
 * The source file is not modified.
 */
CopperPinReviewCsvStatus
copper_pin_review_csv_load(Arena *arena, const char *source_path,
                           const CopperPinReviewCsvOptions *options,
                           CopperPinReviewCsvReport *out);

const char *copper_pin_review_csv_status_name(CopperPinReviewCsvStatus status);

#ifdef __cplusplus
}
#endif

#endif
