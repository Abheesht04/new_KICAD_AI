
#ifndef COPPER_GERBER_H
#define COPPER_GERBER_H

#include "arena.h"
#include "g2_types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum GerberStatus {
  GERBER_OK = 0,
  GERBER_PARTIAL,
  GERBER_ERR_ARGUMENT,
  GERBER_ERR_SYNTAX,
  GERBER_ERR_FORMAT,
  GERBER_ERR_RANGE,
  GERBER_ERR_MEMORY,
  GERBER_ERR_LIMIT
} GerberStatus;

typedef enum GerberUnits {
  GERBER_UNITS_UNKNOWN = 0,
  GERBER_UNITS_MM,
  GERBER_UNITS_INCH
} GerberUnits;

typedef enum GerberPolarity {
  GERBER_POLARITY_DARK = 0,
  GERBER_POLARITY_CLEAR
} GerberPolarity;

typedef enum GerberInterpolation {
  GERBER_INTERPOLATION_LINEAR = 0,
  GERBER_INTERPOLATION_CW,
  GERBER_INTERPOLATION_CCW
} GerberInterpolation;

typedef enum GerberApertureKind {
  GERBER_APERTURE_UNKNOWN = 0,
  GERBER_APERTURE_CIRCLE,
  GERBER_APERTURE_RECTANGLE,
  GERBER_APERTURE_OBROUND,
  GERBER_APERTURE_POLYGON,
  GERBER_APERTURE_MACRO
} GerberApertureKind;

typedef enum GerberZeroSuppression {
  GERBER_ZERO_SUPPRESSION_UNKNOWN = 0,
  GERBER_ZERO_SUPPRESSION_LEADING,
  GERBER_ZERO_SUPPRESSION_TRAILING,
  GERBER_ZERO_SUPPRESSION_NONE
} GerberZeroSuppression;

typedef struct GerberApertureTransform {
  bool mirror_x;
  bool mirror_y;

  int32_t rotation_mdeg;

  /* 1,000,000 = 1.0 */
  int64_t scale_ppm;

} GerberApertureTransform;

typedef enum GerberAttributeKind {
  GERBER_ATTRIBUTE_FILE = 0,
  GERBER_ATTRIBUTE_APERTURE,
  GERBER_ATTRIBUTE_OBJECT,
  GERBER_ATTRIBUTE_DELETE
} GerberAttributeKind;

typedef struct GerberAttribute {
  GerberAttributeKind kind;
  const char *name;
  const char *value;
  uint64_t sequence;
  size_t source_offset;
} GerberAttribute;

typedef struct GerberAperture {

  uint32_t code;

  GerberApertureKind kind;

  G2Nm width_nm;
  G2Nm height_nm;
  G2Nm hole_diameter_nm;

  uint32_t vertices;
  int32_t rotation_mdeg;

  const char *macro_name;

  bool supported;

} GerberAperture;

/* MOVE is retained in the ordered command/event stream to reconstruct modal
 * coordinates; per Gerber semantics D02 creates no deposited image artwork. */
typedef enum GerberImageObjectKind {

  GERBER_OBJECT_MOVE = 0,
  GERBER_OBJECT_DRAW,
  GERBER_OBJECT_FLASH,

  GERBER_OBJECT_REGION_BEGIN,
  GERBER_OBJECT_REGION_EDGE,
  GERBER_OBJECT_REGION_END

} GerberImageObjectKind;

typedef struct GerberImageObject {

  uint64_t sequence;

  GerberImageObjectKind kind;
  GerberPolarity polarity;
  GerberInterpolation interpolation;

  uint32_t aperture_code;

  G2Point start;
  G2Point end;

  G2Nm offset_i_nm;
  G2Nm offset_j_nm;

  bool has_start;
  bool has_end;
  bool has_arc_offsets;

  uint32_t region_id;

  size_t source_offset;
  size_t source_length;
  GerberApertureTransform transform;

  bool multi_quadrant;

} GerberImageObject;

typedef enum GerberIssueCode {

  GERBER_ISSUE_NONE = 0,

  GERBER_ISSUE_UNKNOWN_COMMAND,
  GERBER_ISSUE_UNSUPPORTED_APERTURE_MACRO,
  GERBER_ISSUE_UNSUPPORTED_APERTURE_BLOCK,
  GERBER_ISSUE_UNSUPPORTED_STEP_REPEAT,
  GERBER_ISSUE_UNSUPPORTED_INTERPOLATION,
  GERBER_ISSUE_INVALID_COORDINATE,
  GERBER_ISSUE_UNDEFINED_APERTURE,
  GERBER_ISSUE_MISSING_END,
  GERBER_ISSUE_INVALID_REGION,
  GERBER_ISSUE_DUPLICATE_APERTURE,
  GERBER_ISSUE_LEGACY_SINGLE_QUADRANT_ARC,
  GERBER_ISSUE_UNCLOSED_REGION_CONTOUR

} GerberIssueCode;

typedef struct GerberIssue {

  GerberIssueCode code;

  size_t source_offset;
  size_t source_length;

} GerberIssue;

typedef struct GerberFile {

  GerberUnits units;

  uint8_t integer_digits;
  uint8_t fractional_digits;

  bool absolute_coordinates;

  GerberPolarity current_polarity;

  GerberAperture *apertures;
  size_t aperture_count;

  GerberImageObject *objects;
  size_t object_count;

  GerberIssue *issues;
  size_t issue_count;

  GerberAttribute *attributes;
  size_t attribute_count;

  size_t unsupported_count;

  const char *file_function;

  bool format_valid;
  bool legacy_format_used;
  bool terminated;
  bool complete;

  GerberZeroSuppression zero_suppression;

} GerberFile;

typedef struct GerberParseOptions {

  size_t max_objects;
  size_t max_apertures;
  size_t max_issues;
  size_t max_attributes;

} GerberParseOptions;

GerberStatus gerber_parse(Arena *arena, const char *text, size_t length,
                          const GerberParseOptions *options, GerberFile *out);

const char *gerber_status_name(GerberStatus status);

#ifdef __cplusplus
}
#endif

#endif
