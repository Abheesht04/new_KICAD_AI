
#ifndef COPPER_R5_KICAD_DRC_H
#define COPPER_R5_KICAD_DRC_H

#include "arena.h"
#include "g2_types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum R5KicadDrcStatus {
  R5_KICAD_DRC_OK = 0,
  R5_KICAD_DRC_PARTIAL,
  R5_KICAD_DRC_ERR_ARGUMENT,
  R5_KICAD_DRC_ERR_JSON,
  R5_KICAD_DRC_ERR_SCHEMA,
  R5_KICAD_DRC_ERR_RANGE,
  R5_KICAD_DRC_ERR_MEMORY
} R5KicadDrcStatus;

typedef enum R5KicadDrcDomain {
  R5_DRC_DOMAIN_VIOLATION = 0,
  R5_DRC_DOMAIN_UNCONNECTED,
  R5_DRC_DOMAIN_SCHEMATIC_PARITY
} R5KicadDrcDomain;

typedef enum R5KicadDrcSeverity {
  R5_DRC_SEVERITY_UNKNOWN = 0,
  R5_DRC_SEVERITY_ERROR,
  R5_DRC_SEVERITY_WARNING
} R5KicadDrcSeverity;

typedef enum R5KicadCoordinateUnit {
  R5_DRC_UNITS_MM = 0,
  R5_DRC_UNITS_MILS,
  R5_DRC_UNITS_INCH
} R5KicadCoordinateUnit;

typedef struct R5KicadDrcItem {

  const char *description;
  const char *uuid;

  G2Point position;
  bool has_position;

} R5KicadDrcItem;

typedef struct R5KicadDrcFinding {

  R5KicadDrcDomain domain;
  R5KicadDrcSeverity severity;

  const char *type;
  const char *description;
  const char *comment;
  const char *layer;

  G2Point position;
  bool has_position;

  bool excluded;

  R5KicadDrcItem *items;
  size_t item_count;

} R5KicadDrcFinding;

typedef struct R5KicadIgnoredCheck {
  const char *key;
  const char *description;
} R5KicadIgnoredCheck;

typedef struct R5KicadDrcReport {

  const char *schema;
  const char *kicad_version;
  const char *source;
  const char *date;
  const char *report_type;

  R5KicadCoordinateUnit coordinate_units;

  R5KicadDrcFinding *findings;
  size_t finding_count;

  size_t error_count;
  size_t warning_count;
  size_t excluded_count;
  size_t unknown_severity_count;

  size_t unconnected_count;
  size_t schematic_parity_count;

  bool schema_valid;
  bool complete;

  R5KicadIgnoredCheck *ignored_checks;
  size_t ignored_check_count;

  bool severity_inventory_known;
  bool ignored_check_inventory_known;

  bool includes_error;
  bool includes_warning;
  bool includes_exclusion;

  bool scope_complete;

} R5KicadDrcReport;

typedef struct R5KicadDrcError {

  R5KicadDrcStatus status;

  const char *message;

  size_t byte_offset;
  size_t finding_index;
  size_t item_index;

} R5KicadDrcError;

/*
 * Parse native KiCad DRC JSON.
 *
 * All returned strings, findings and items are arena-owned.
 * The input JSON buffer need not outlive the function.
 *
 * Unknown future severities produce PARTIAL, not PASS.
 * Malformed required fields produce a schema error.
 */
R5KicadDrcStatus r5_kicad_drc_parse(Arena *arena, const char *json,
                                    size_t json_length, R5KicadDrcReport *out,
                                    R5KicadDrcError *error);

const char *r5_kicad_drc_status_name(R5KicadDrcStatus status);

#ifdef __cplusplus
}
#endif

#endif
