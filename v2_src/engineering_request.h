
#ifndef COPPER_ENGINEERING_REQUEST_H
#define COPPER_ENGINEERING_REQUEST_H

#include "arena.h"
#include "filesystem.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define COPPER_ENGINEERING_REQUEST_SCHEMA "copper.engineering-request"
#define COPPER_ENGINEERING_REQUEST_VERSION 1u
#define COPPER_ENGINEERING_REQUEST_MAX_SOURCES 64u

typedef enum CopperRequestSourceKind {
  COPPER_REQUEST_SOURCE_CSV = 0,
  COPPER_REQUEST_SOURCE_KICAD_SCHEMATIC,
  COPPER_REQUEST_SOURCE_KICAD_BOARD,
  COPPER_REQUEST_SOURCE_KICAD_PROJECT,
  COPPER_REQUEST_SOURCE_KICAD_NETLIST,
  COPPER_REQUEST_SOURCE_DATASHEET,
  COPPER_REQUEST_SOURCE_OTHER
} CopperRequestSourceKind;

typedef enum CopperRequestSourceStatus {
  COPPER_REQUEST_SOURCE_DECLARED = 0,
  COPPER_REQUEST_SOURCE_AVAILABLE,
  COPPER_REQUEST_SOURCE_UNREADABLE,
  COPPER_REQUEST_SOURCE_UNSUPPORTED
} CopperRequestSourceStatus;

typedef struct CopperRequestSource {
  const char *source_id;
  CopperRequestSourceKind kind;

  /* Original path supplied by the user. */
  const char *supplied_path;

  /* Normalized, resolved path used by Copper. */
  const char *resolved_path;

  /* Lowercase SHA-256 hexadecimal digest. */
  const char *sha256;

  CopperRequestSourceStatus status;
} CopperRequestSource;

typedef struct CopperEngineeringRequest {
  Arena storage;

  uint32_t schema_version;

  const char *prompt;
  const char *project_root;

  CopperRequestSource *sources;
  size_t source_count;
  size_t source_capacity;

  bool initialized;
} CopperEngineeringRequest;

typedef enum CopperEngineeringRequestStatus {
  COPPER_REQUEST_OK = 0,
  COPPER_REQUEST_ERR_ARGUMENT,
  COPPER_REQUEST_ERR_MEMORY,
  COPPER_REQUEST_ERR_PROJECT_ROOT,
  COPPER_REQUEST_ERR_SOURCE_LIMIT,
  COPPER_REQUEST_ERR_SOURCE_PATH,
  COPPER_REQUEST_ERR_SOURCE_NOT_FOUND,
  COPPER_REQUEST_ERR_SOURCE_IS_DIRECTORY,
  COPPER_REQUEST_ERR_SOURCE_NOT_FILE,
  COPPER_REQUEST_ERR_SOURCE_HASH,
  COPPER_REQUEST_ERR_SOURCE_CHANGED,
  COPPER_REQUEST_ERR_INVALID_STATE
} CopperEngineeringRequestStatus;

typedef struct CopperEngineeringRequestError {
  CopperEngineeringRequestStatus code;
  FsStatus filesystem_code;
  const char *message;
} CopperEngineeringRequestError;

/*
 * project_root may be NULL, in which case the current
 * working directory is used.
 *
 * The request owns all strings and source-array memory.
 */
CopperEngineeringRequestStatus
copper_engineering_request_init(CopperEngineeringRequest *request,
                                const char *prompt, const char *project_root,
                                CopperEngineeringRequestError *error);

/*
 * Adds one existing regular file.
 *
 * Absolute Windows drive paths, UNC paths and POSIX paths
 * are accepted.
 *
 * Relative paths are resolved against project_root.
 *
 * Directories are deliberately rejected in this version.
 */
CopperEngineeringRequestStatus
copper_engineering_request_add_source(CopperEngineeringRequest *request,
                                      const char *supplied_path,
                                      CopperEngineeringRequestError *error);

/*
 * Checks the request and re-hashes all registered files.
 * Detects changes since source registration.
 */
CopperEngineeringRequestStatus
copper_engineering_request_validate(const CopperEngineeringRequest *request,
                                    CopperEngineeringRequestError *error);

void copper_engineering_request_destroy(CopperEngineeringRequest *request);

const char *
copper_engineering_request_status_name(CopperEngineeringRequestStatus status);

#ifdef __cplusplus
}
#endif

#endif
