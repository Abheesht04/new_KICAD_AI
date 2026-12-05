#ifndef COPPER_R3_H
#define COPPER_R3_H

#include "design_intent.h"
#include "json_extractor.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_R3_SCHEMA "copper.r3-engineering-intent"
#define COPPER_R3_SCHEMA_VERSION 1u

typedef enum CopperR3Status {
  COPPER_R3_OK = 0,
  COPPER_R3_ERR_ARGUMENT,
  COPPER_R3_ERR_JSON,
  COPPER_R3_ERR_SCHEMA,
  COPPER_R3_ERR_TYPE,
  COPPER_R3_ERR_RANGE,
  COPPER_R3_ERR_DUPLICATE,
  COPPER_R3_ERR_MEMORY,
  COPPER_R3_ERR_CONFLICT
} CopperR3Status;

typedef enum CopperR3Quantity {
  COPPER_R3_Q_INVALID = 0,
  COPPER_R3_Q_VOLTAGE,
  COPPER_R3_Q_CURRENT,
  COPPER_R3_Q_POWER,
  COPPER_R3_Q_RESISTANCE,
  COPPER_R3_Q_TEMPERATURE,
  COPPER_R3_Q_LENGTH,
  COPPER_R3_Q_LAYERS,
  COPPER_R3_Q_COST
} CopperR3Quantity;

typedef enum CopperR3Check {
  COPPER_R3_CHECK_INVALID = 0,
  COPPER_R3_CHECK_MNA_DC,
  COPPER_R3_CHECK_MNA_AC,
  COPPER_R3_CHECK_MNA_TRAN,
  COPPER_R3_CHECK_GEOMETRY,
  COPPER_R3_CHECK_DFM,
  COPPER_R3_CHECK_BOM,
  COPPER_R3_CHECK_CATALOGUE
} CopperR3Check;

typedef enum CopperR3AssumptionState {
  COPPER_R3_ASSUMPTION_PROPOSED = 0,
  COPPER_R3_ASSUMPTION_CONFIRMED,
  COPPER_R3_ASSUMPTION_REJECTED
} CopperR3AssumptionState;

typedef enum CopperR3Readiness {
  COPPER_R3_READY = 0,
  COPPER_R3_NEEDS_CLARIFICATION,
  COPPER_R3_HAS_UNCONFIRMED_REQUIRED_ASSUMPTIONS,
  COPPER_R3_INVALID,
  COPPER_R3_HAS_REJECTED_REQUIRED_ASSUMPTIONS
} CopperR3Readiness;

typedef struct CopperR3Requirement {
  const char *id;
  const char *quantity_text;
  const char *subject_kind;
  const char *subject;
  const char *condition;
  const char *check_text;
  const char *unit;
  const char *canonical_unit;
  CopperR3Quantity quantity;
  CopperR3Check check;
  bool has_minimum;
  bool has_maximum;
  int64_t minimum;
  int64_t maximum;
  bool has_frequency_hz;
  double frequency_hz;
  bool has_time_step_s;
  double time_step_s;
  bool has_stop_time_s;
  double stop_time_s;
  const char *source_text;
  const char *source_language;
} CopperR3Requirement;

typedef struct CopperR3Assumption {
  const char *id;
  const char *statement;
  const char *value;
  const char *unit;
  const char *rationale;
  const char *source_text;
  const char *source_language;
  CopperR3AssumptionState state;
  bool required_to_proceed;
} CopperR3Assumption;

typedef struct CopperR3Constraint {
  const char *id;
  const char *kind;
  const char *subject;
  const char *value;
  const char *unit;
  const char *canonical_unit;
  const char *source_text;
  bool mandatory;
  bool has_canonical_value;
  int64_t canonical_value;
} CopperR3Constraint;

typedef struct CopperR3Clarification {
  const char *id;
  const char *question;
  const char *reason;
  const char *blocking_requirement_id;
  const char *resolution;
  bool blocking;
  bool resolved;
} CopperR3Clarification;

typedef struct CopperR3Intent {
  uint32_t schema_version;
  const char *source_language;
  const char *original_request;
  CopperR3Requirement *requirements;
  size_t requirement_count;
  CopperR3Assumption *assumptions;
  size_t assumption_count;
  CopperR3Constraint *constraints;
  size_t constraint_count;
  CopperR3Clarification *clarifications;
  size_t clarification_count;
  bool extraction_complete;
  bool user_requested_autonomous_completion;
  bool has_design;
  CopperDesignIntent design;
} CopperR3Intent;

typedef struct CopperR3Error {
  CopperR3Status status;
  size_t item_index;
  const char *field;
  const char *message;
  CopperJsonError json_error;
} CopperR3Error;

CopperR3Status copper_r3_parse(Arena *arena, const char *json,
                               size_t json_length, CopperR3Intent *out,
                               CopperR3Error *error);
CopperR3Readiness copper_r3_readiness(const CopperR3Intent *intent);
const char *copper_r3_status_name(CopperR3Status status);
const char *copper_r3_readiness_name(CopperR3Readiness readiness);

#ifdef __cplusplus
}
#endif
#endif
