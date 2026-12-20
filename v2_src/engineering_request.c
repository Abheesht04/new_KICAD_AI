
#include "engineering_request.h"

#include <stdio.h>
#include <string.h>

#define COPPER_REQUEST_ARENA_CHUNK (8u * 1024u)
#define COPPER_REQUEST_PROMPT_MAX (32u * 1024u)

static void request_set_error(CopperEngineeringRequestError *error,
                              CopperEngineeringRequestStatus code,
                              FsStatus filesystem_code, const char *message) {
  if (error == NULL)
    return;

  error->code = code;
  error->filesystem_code = filesystem_code;
  error->message = message;
}

static const char *request_copy_string(Arena *arena, const char *value) {
  if (arena == NULL || value == NULL)
    return NULL;

  size_t length = strlen(value);

  if (length == SIZE_MAX)
    return NULL;

  char *copy = (char *)arena_alloc(arena, length + 1u);

  if (copy == NULL)
    return NULL;

  memcpy(copy, value, length + 1u);
  return copy;
}

/* ASCII case-insensitive extension comparison. */
static bool request_extension_is(const char *path, const char *extension) {
  if (path == NULL || extension == NULL)
    return false;

  const char *base = path;

  for (const char *p = path; *p != '\0'; ++p) {
    if (*p == '/' || *p == '\\')
      base = p + 1;
  }

  const char *dot = strrchr(base, '.');

  if (dot == NULL)
    return false;

  ++dot;

  size_t extension_length = strlen(extension);

  if (strlen(dot) != extension_length)
    return false;

  for (size_t i = 0; i < extension_length; ++i) {
    char a = dot[i];
    char b = extension[i];

    if (a >= 'A' && a <= 'Z')
      a = (char)(a - 'A' + 'a');

    if (b >= 'A' && b <= 'Z')
      b = (char)(b - 'A' + 'a');

    if (a != b)
      return false;
  }

  return true;
}

static CopperRequestSourceKind request_source_kind(const char *path) {
  if (request_extension_is(path, "csv"))
    return COPPER_REQUEST_SOURCE_CSV;

  if (request_extension_is(path, "kicad_sch") ||
      request_extension_is(path, "sch"))
    return COPPER_REQUEST_SOURCE_KICAD_SCHEMATIC;

  if (request_extension_is(path, "kicad_pcb") ||
      request_extension_is(path, "pcb"))
    return COPPER_REQUEST_SOURCE_KICAD_BOARD;

  if (request_extension_is(path, "kicad_pro") ||
      request_extension_is(path, "pro"))
    return COPPER_REQUEST_SOURCE_KICAD_PROJECT;

  if (request_extension_is(path, "net"))
    return COPPER_REQUEST_SOURCE_KICAD_NETLIST;

  if (request_extension_is(path, "pdf"))
    return COPPER_REQUEST_SOURCE_DATASHEET;

  return COPPER_REQUEST_SOURCE_OTHER;
}

/*
 * Reject Windows drive-relative syntax such as C:file.
 * Require C:\file or C:/file instead.
 */
static bool request_is_drive_relative_path(const char *path) {
  if (path == NULL || path[0] == '\0' || path[1] != ':')
    return false;

  bool drive_letter =
      (path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z');

  return drive_letter && path[2] != '/' && path[2] != '\\';
}

/*
 * Resolve a user's input path to an existing regular file.
 */
static CopperEngineeringRequestStatus request_resolve_file_path(
    const CopperEngineeringRequest *request, const char *supplied_path,
    char resolved_path[FS_PATH_MAX], CopperEngineeringRequestError *error) {
  char candidate[FS_PATH_MAX];
  FsStatus fs_status;

  if (request_is_drive_relative_path(supplied_path)) {
    request_set_error(
        error, COPPER_REQUEST_ERR_SOURCE_PATH, FS_ERR_INVALID_PATH,
        "Drive-relative paths are ambiguous. Use C:\\folder\\file.");

    return COPPER_REQUEST_ERR_SOURCE_PATH;
  }

  if (fs_path_is_absolute(supplied_path)) {
    fs_status = fs_path_absolute(candidate, sizeof(candidate), supplied_path);
  } else {
    fs_status = fs_path_join(candidate, sizeof(candidate),
                             request->project_root, supplied_path);

    if (fs_status == FS_OK) {
      char absolute[FS_PATH_MAX];

      fs_status = fs_path_absolute(absolute, sizeof(absolute), candidate);

      if (fs_status == FS_OK)
        memcpy(candidate, absolute, strlen(absolute) + 1u);
    }
  }

  if (fs_status != FS_OK) {
    request_set_error(error, COPPER_REQUEST_ERR_SOURCE_PATH, fs_status,
                      "Source path could not be normalized.");

    return COPPER_REQUEST_ERR_SOURCE_PATH;
  }

  fs_status = fs_path_resolve_existing(resolved_path, FS_PATH_MAX, candidate);

  if (fs_status != FS_OK) {
    CopperEngineeringRequestStatus code =
        fs_status == FS_ERR_NOT_FOUND ? COPPER_REQUEST_ERR_SOURCE_NOT_FOUND
                                      : COPPER_REQUEST_ERR_SOURCE_PATH;

    request_set_error(error, code, fs_status,
                      "Source path does not resolve to an existing file.");

    return code;
  }

  if (fs_directory_exists(resolved_path)) {
    request_set_error(
        error, COPPER_REQUEST_ERR_SOURCE_IS_DIRECTORY, FS_OK,
        "Folder intake is not implemented yet. Provide an individual file.");

    return COPPER_REQUEST_ERR_SOURCE_IS_DIRECTORY;
  }

  if (!fs_file_exists(resolved_path)) {
    request_set_error(error, COPPER_REQUEST_ERR_SOURCE_NOT_FILE, FS_OK,
                      "Source path is not a regular file.");

    return COPPER_REQUEST_ERR_SOURCE_NOT_FILE;
  }

  return COPPER_REQUEST_OK;
}

CopperEngineeringRequestStatus
copper_engineering_request_init(CopperEngineeringRequest *request,
                                const char *prompt, const char *project_root,
                                CopperEngineeringRequestError *error) {
  char cwd[FS_PATH_MAX];
  char absolute_root[FS_PATH_MAX];
  char resolved_root[FS_PATH_MAX];

  const char *root_input = project_root;
  FsStatus fs_status;

  request_set_error(error, COPPER_REQUEST_OK, FS_OK, "ok");

  if (request == NULL || prompt == NULL || prompt[0] == '\0' ||
      strlen(prompt) > COPPER_REQUEST_PROMPT_MAX) {

    request_set_error(error, COPPER_REQUEST_ERR_ARGUMENT, FS_ERR_ARGUMENT,
                      "A non-empty prompt of at most 32 KiB is required.");

    return COPPER_REQUEST_ERR_ARGUMENT;
  }

  memset(request, 0, sizeof(*request));
  arena_init(&request->storage, COPPER_REQUEST_ARENA_CHUNK);

  if (root_input == NULL) {
    fs_status = fs_get_current_directory(cwd, sizeof(cwd));

    if (fs_status != FS_OK) {
      request_set_error(error, COPPER_REQUEST_ERR_PROJECT_ROOT, fs_status,
                        "Could not obtain the current working directory.");

      copper_engineering_request_destroy(request);
      return COPPER_REQUEST_ERR_PROJECT_ROOT;
    }

    root_input = cwd;
  }

  fs_status =
      fs_path_absolute(absolute_root, sizeof(absolute_root), root_input);

  if (fs_status == FS_OK) {
    fs_status = fs_path_resolve_existing(resolved_root, sizeof(resolved_root),
                                         absolute_root);
  }

  if (fs_status != FS_OK || !fs_directory_exists(resolved_root)) {

    request_set_error(error, COPPER_REQUEST_ERR_PROJECT_ROOT,
                      fs_status == FS_OK ? FS_ERR_NOT_DIRECTORY : fs_status,
                      "Project root must be an existing directory.");

    copper_engineering_request_destroy(request);
    return COPPER_REQUEST_ERR_PROJECT_ROOT;
  }

  request->prompt = request_copy_string(&request->storage, prompt);

  request->project_root = request_copy_string(&request->storage, resolved_root);

  if (request->prompt == NULL || request->project_root == NULL) {

    request_set_error(error, COPPER_REQUEST_ERR_MEMORY, FS_ERR_OUT_OF_MEMORY,
                      "Could not allocate engineering request strings.");

    copper_engineering_request_destroy(request);
    return COPPER_REQUEST_ERR_MEMORY;
  }

  request->schema_version = COPPER_ENGINEERING_REQUEST_VERSION;
  request->initialized = true;

  return COPPER_REQUEST_OK;
}

CopperEngineeringRequestStatus
copper_engineering_request_add_source(CopperEngineeringRequest *request,
                                      const char *supplied_path,
                                      CopperEngineeringRequestError *error) {
  char resolved_path[FS_PATH_MAX];
  char digest[FS_SHA256_HEX_SIZE];
  char source_id[32];

  CopperEngineeringRequestStatus status;
  CopperRequestSource *new_sources;
  size_t new_capacity;

  request_set_error(error, COPPER_REQUEST_OK, FS_OK, "ok");

  if (request == NULL || !request->initialized || supplied_path == NULL ||
      supplied_path[0] == '\0') {

    request_set_error(
        error, COPPER_REQUEST_ERR_ARGUMENT, FS_ERR_ARGUMENT,
        "An initialized request and non-empty source path are required.");

    return COPPER_REQUEST_ERR_ARGUMENT;
  }

  if (request->source_count >= COPPER_ENGINEERING_REQUEST_MAX_SOURCES) {
    request_set_error(error, COPPER_REQUEST_ERR_SOURCE_LIMIT, FS_ERR_RANGE,
                      "A request supports at most 64 source files.");

    return COPPER_REQUEST_ERR_SOURCE_LIMIT;
  }

  status =
      request_resolve_file_path(request, supplied_path, resolved_path, error);

  if (status != COPPER_REQUEST_OK)
    return status;

  FsStatus hash_status = fs_sha256_file_hex(resolved_path, digest);

  if (hash_status != FS_OK) {
    request_set_error(error, COPPER_REQUEST_ERR_SOURCE_HASH, hash_status,
                      "Could not read and hash source file.");

    return COPPER_REQUEST_ERR_SOURCE_HASH;
  }

  (void)snprintf(source_id, sizeof(source_id), "source-%06zu",
                 request->source_count + 1u);

  const char *saved_supplied =
      request_copy_string(&request->storage, supplied_path);

  const char *saved_resolved =
      request_copy_string(&request->storage, resolved_path);

  const char *saved_digest = request_copy_string(&request->storage, digest);

  const char *saved_id = request_copy_string(&request->storage, source_id);

  if (saved_supplied == NULL || saved_resolved == NULL ||
      saved_digest == NULL || saved_id == NULL) {

    request_set_error(error, COPPER_REQUEST_ERR_MEMORY, FS_ERR_OUT_OF_MEMORY,
                      "Could not allocate source metadata.");

    return COPPER_REQUEST_ERR_MEMORY;
  }

  if (request->source_count == request->source_capacity) {
    new_capacity =
        request->source_capacity == 0u ? 4u : request->source_capacity * 2u;

    if (new_capacity > COPPER_ENGINEERING_REQUEST_MAX_SOURCES)
      new_capacity = COPPER_ENGINEERING_REQUEST_MAX_SOURCES;

    new_sources = (CopperRequestSource *)arena_alloc_array(
        &request->storage, sizeof(*new_sources), new_capacity);

    if (new_sources == NULL) {
      request_set_error(error, COPPER_REQUEST_ERR_MEMORY, FS_ERR_OUT_OF_MEMORY,
                        "Could not grow source list.");

      return COPPER_REQUEST_ERR_MEMORY;
    }

    if (request->source_count != 0u) {
      memcpy(new_sources, request->sources,
             request->source_count * sizeof(*new_sources));
    }

    request->sources = new_sources;
    request->source_capacity = new_capacity;
  }

  CopperRequestSource *source = &request->sources[request->source_count];

  source->source_id = saved_id;
  source->kind = request_source_kind(resolved_path);
  source->supplied_path = saved_supplied;
  source->resolved_path = saved_resolved;
  source->sha256 = saved_digest;
  source->status = COPPER_REQUEST_SOURCE_AVAILABLE;

  ++request->source_count;

  return COPPER_REQUEST_OK;
}

CopperEngineeringRequestStatus
copper_engineering_request_validate(const CopperEngineeringRequest *request,
                                    CopperEngineeringRequestError *error) {
  char actual_digest[FS_SHA256_HEX_SIZE];

  request_set_error(error, COPPER_REQUEST_OK, FS_OK, "ok");

  if (request == NULL || !request->initialized ||
      request->schema_version != COPPER_ENGINEERING_REQUEST_VERSION ||
      request->prompt == NULL || request->prompt[0] == '\0' ||
      request->project_root == NULL ||
      !fs_directory_exists(request->project_root) ||
      (request->source_count != 0u && request->sources == NULL)) {

    request_set_error(
        error, COPPER_REQUEST_ERR_INVALID_STATE, FS_ERR_ARGUMENT,
        "Engineering request structure is incomplete or invalid.");

    return COPPER_REQUEST_ERR_INVALID_STATE;
  }

  for (size_t i = 0; i < request->source_count; ++i) {
    const CopperRequestSource *source = &request->sources[i];

    if (source->status != COPPER_REQUEST_SOURCE_AVAILABLE ||
        source->resolved_path == NULL || source->sha256 == NULL ||
        !fs_file_exists(source->resolved_path)) {

      request_set_error(error, COPPER_REQUEST_ERR_SOURCE_CHANGED,
                        FS_ERR_NOT_FOUND,
                        "A source file is no longer available.");

      return COPPER_REQUEST_ERR_SOURCE_CHANGED;
    }

    FsStatus hash_status =
        fs_sha256_file_hex(source->resolved_path, actual_digest);

    if (hash_status != FS_OK || strcmp(actual_digest, source->sha256) != 0) {

      request_set_error(error, COPPER_REQUEST_ERR_SOURCE_CHANGED, hash_status,
                        "A source file changed after request intake.");

      return COPPER_REQUEST_ERR_SOURCE_CHANGED;
    }
  }

  return COPPER_REQUEST_OK;
}

void copper_engineering_request_destroy(CopperEngineeringRequest *request) {
  if (request == NULL)
    return;

  arena_destroy(&request->storage);
  memset(request, 0, sizeof(*request));
}

const char *
copper_engineering_request_status_name(CopperEngineeringRequestStatus status) {
  switch (status) {
  case COPPER_REQUEST_OK:
    return "ok";
  case COPPER_REQUEST_ERR_ARGUMENT:
    return "argument";
  case COPPER_REQUEST_ERR_MEMORY:
    return "memory";
  case COPPER_REQUEST_ERR_PROJECT_ROOT:
    return "project-root";
  case COPPER_REQUEST_ERR_SOURCE_LIMIT:
    return "source-limit";
  case COPPER_REQUEST_ERR_SOURCE_PATH:
    return "source-path";
  case COPPER_REQUEST_ERR_SOURCE_NOT_FOUND:
    return "source-not-found";
  case COPPER_REQUEST_ERR_SOURCE_IS_DIRECTORY:
    return "source-is-directory";
  case COPPER_REQUEST_ERR_SOURCE_NOT_FILE:
    return "source-not-file";
  case COPPER_REQUEST_ERR_SOURCE_HASH:
    return "source-hash";
  case COPPER_REQUEST_ERR_SOURCE_CHANGED:
    return "source-changed";
  case COPPER_REQUEST_ERR_INVALID_STATE:
    return "invalid-state";
  default:
    return "unknown";
  }
}
