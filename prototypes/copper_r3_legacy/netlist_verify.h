#ifndef COPPER_NETLIST_VERIFY_H
#define COPPER_NETLIST_VERIFY_H

#include "topology.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CopperNetlistVerifyStatus {
  COPPER_NETLIST_VERIFY_PASS = 0,
  COPPER_NETLIST_VERIFY_FAIL,
  COPPER_NETLIST_VERIFY_UNVERIFIED,
  COPPER_NETLIST_VERIFY_ERR_ARGUMENT,
  COPPER_NETLIST_VERIFY_ERR_MEMORY
} CopperNetlistVerifyStatus;

typedef enum CopperNetlistVerifySeverity {
  COPPER_NETLIST_VERIFY_INFO = 0,
  COPPER_NETLIST_VERIFY_WARNING,
  COPPER_NETLIST_VERIFY_FAILURE,
  COPPER_NETLIST_VERIFY_GAP
} CopperNetlistVerifySeverity;

typedef enum CopperSingleConnectionPolicy {
  COPPER_SINGLE_CONNECTION_IGNORE = 0,
  COPPER_SINGLE_CONNECTION_WARN,
  COPPER_SINGLE_CONNECTION_FAIL
} CopperSingleConnectionPolicy;

typedef struct CopperNetlistVerifyOptions {
  bool require_footprint_pad_mapping;
  bool require_electrical_pin_types;
  CopperSingleConnectionPolicy single_connection_policy;
} CopperNetlistVerifyOptions;

typedef struct CopperNetlistVerifyIssue {
  CopperNetlistVerifySeverity severity;
  const char *rule_id;
  const char *reason_code;
  const char *reference;
  const char *pin;
  const char *net;
  const char *message;
} CopperNetlistVerifyIssue;

typedef struct CopperNetlistVerifyResult {
  CopperNetlistVerifyStatus status;
  CopperNetlistVerifyIssue *issues;

  size_t issue_count;
  size_t issue_capacity;
  size_t dropped_issue_count;

  size_t pass_count;
  size_t fail_count;
  size_t unverified_count;
  size_t warning_count;

  bool complete;
  bool passed;
} CopperNetlistVerifyResult;

CopperNetlistVerifyOptions copper_netlist_verify_default_options(void);

CopperNetlistVerifyStatus
copper_netlist_verify(Arena *arena, const CopperTopology *topology,
                      const CopperNetlistVerifyOptions *options,
                      CopperNetlistVerifyResult *out);

const char *copper_netlist_verify_status_name(CopperNetlistVerifyStatus status);

const char *
copper_netlist_verify_severity_name(CopperNetlistVerifySeverity severity);

#ifdef __cplusplus
}
#endif

#endif
