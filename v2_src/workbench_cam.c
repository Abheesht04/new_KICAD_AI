#include "workbench_cam.h"

#include "board.h"
#include "excellon.h"
#include "filesystem.h"
#include "gerber.h"
#include "sha256.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

typedef struct CamBuffer {
  char *data;
  size_t length;
  size_t capacity;
} CamBuffer;

static int cam_spawn(const char *exe, const char *const *args) {
#ifdef _WIN32
  intptr_t rc = _spawnv(_P_WAIT, exe, args);
  return rc == 0 ? 0 : 1;
#else
  pid_t child = fork();
  if (child < 0)
    return 1;
  if (child == 0) {
    execv(exe, (char *const *)args);
    _exit(127);
  }
  int status = 0;
  while (waitpid(child, &status, 0) < 0) {
    if (errno != EINTR)
      return 1;
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : 1;
#endif
}

static int buffer_reserve(CamBuffer *b, size_t extra) {
  if (!b || extra > SIZE_MAX - b->length - 1u)
    return 0;
  size_t need = b->length + extra + 1u;
  if (need <= b->capacity)
    return 1;
  size_t cap = b->capacity ? b->capacity : 1024u;
  while (cap < need) {
    if (cap > SIZE_MAX / 2u) {
      cap = need;
      break;
    }
    cap *= 2u;
  }
  char *next = (char *)realloc(b->data, cap);
  if (!next)
    return 0;
  b->data = next;
  b->capacity = cap;
  return 1;
}

static int buffer_append(CamBuffer *b, const char *s) {
  size_t n = s ? strlen(s) : 0u;
  if (!buffer_reserve(b, n))
    return 0;
  if (n)
    memcpy(b->data + b->length, s, n);
  b->length += n;
  b->data[b->length] = '\0';
  return 1;
}

static int buffer_printf(CamBuffer *b, const char *fmt, ...) {
  va_list ap, copy;
  va_start(ap, fmt);
  va_copy(copy, ap);
  int n = vsnprintf(NULL, 0, fmt, copy);
  va_end(copy);
  if (n < 0 || !buffer_reserve(b, (size_t)n)) {
    va_end(ap);
    return 0;
  }
  (void)vsnprintf(b->data + b->length, b->capacity - b->length, fmt, ap);
  va_end(ap);
  b->length += (size_t)n;
  return 1;
}

static int buffer_json_string(CamBuffer *b, const char *s) {
  if (!buffer_append(b, "\""))
    return 0;
  for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; ++p) {
    char escaped[7];
    switch (*p) {
    case '"':
      if (!buffer_append(b, "\\\"")) return 0;
      break;
    case '\\':
      if (!buffer_append(b, "\\\\")) return 0;
      break;
    case '\b':
      if (!buffer_append(b, "\\b")) return 0;
      break;
    case '\f':
      if (!buffer_append(b, "\\f")) return 0;
      break;
    case '\n':
      if (!buffer_append(b, "\\n")) return 0;
      break;
    case '\r':
      if (!buffer_append(b, "\\r")) return 0;
      break;
    case '\t':
      if (!buffer_append(b, "\\t")) return 0;
      break;
    default:
      if (*p < 0x20u) {
        (void)snprintf(escaped, sizeof(escaped), "\\u%04x", (unsigned)*p);
        if (!buffer_append(b, escaped)) return 0;
      } else {
        char c[2] = {(char)*p, '\0'};
        if (!buffer_append(b, c)) return 0;
      }
      break;
    }
  }
  return buffer_append(b, "\"");
}

static int has_extension(const char *name, const char *extension) {
  size_t n = name ? strlen(name) : 0u;
  size_t e = strlen(extension);
  if (n <= e)
    return 0;
  const char *p = name + n - e;
  for (size_t i = 0; i < e; ++i)
    if (tolower((unsigned char)p[i]) != tolower((unsigned char)extension[i]))
      return 0;
  return 1;
}

static int parse_gerber_directory(const char *dir, CamBuffer *items,
                                  size_t *out_count, size_t *out_objects,
                                  size_t *out_issues,
                                  size_t *out_unsupported,
                                  size_t *out_hard_errors) {
  FsDirectoryListing listing = {0};
  if (!items || !out_count || !out_objects || !out_issues ||
      !out_unsupported || !out_hard_errors ||
      fs_list_directory(dir, &listing) != FS_OK)
    return 0;
  size_t count = 0, objects = 0, issues = 0, unsupported = 0,
         hard_errors = 0;
  for (size_t i = 0; i < listing.count; ++i) {
    const char *name = listing.entries[i].name;
    if (!listing.entries[i].is_regular_file || !has_extension(name, ".gbr"))
      continue;
    char path[FS_PATH_MAX], hash[65];
    if (fs_path_join(path, sizeof(path), dir, name) != FS_OK ||
        fs_sha256_file_hex(path, hash) != FS_OK) {
      fs_free_directory_listing(&listing);
      return 0;
    }
    Arena arena;
    arena_init(&arena, 65536u);
    const unsigned char *bytes = NULL;
    size_t length = 0;
    GerberFile file = {0};
    GerberStatus status = GERBER_ERR_ARGUMENT;
    if (fs_read_file_arena(&arena, path, &bytes, &length) == FS_OK)
      status = gerber_parse(&arena, (const char *)bytes, length, NULL, &file);
    size_t object_count = (status == GERBER_OK || status == GERBER_PARTIAL)
                              ? file.object_count : 0u;
    size_t aperture_count = (status == GERBER_OK || status == GERBER_PARTIAL)
                                ? file.aperture_count : 0u;
    size_t issue_count = (status == GERBER_OK || status == GERBER_PARTIAL)
                             ? file.issue_count : 0u;
    size_t unsupported_count = (status == GERBER_OK || status == GERBER_PARTIAL)
                                   ? file.unsupported_count : 0u;
    int first = count == 0u;
    int ok = (first || buffer_append(items, ",")) &&
             buffer_append(items, "{\"name\":") &&
             buffer_json_string(items, name) &&
             buffer_append(items, ",\"sha256\":") &&
             buffer_json_string(items, hash) &&
             buffer_printf(items,
                 ",\"status\":%d,\"complete\":%s,\"objects\":%zu,\"apertures\":%zu,\"issues\":%zu,\"unsupported\":%zu}",
                 (int)status,
                 status == GERBER_OK && file.complete ? "true" : "false",
                 object_count, aperture_count, issue_count, unsupported_count);
    arena_destroy(&arena);
    if (!ok) {
      fs_free_directory_listing(&listing);
      return 0;
    }
    objects += object_count;
    issues += issue_count;
    unsupported += unsupported_count;
    if (status != GERBER_OK && status != GERBER_PARTIAL)
      ++hard_errors;
    ++count;
  }
  fs_free_directory_listing(&listing);
  *out_count = count;
  *out_objects = objects;
  *out_issues = issues;
  *out_unsupported = unsupported;
  *out_hard_errors = hard_errors;
  return 1;
}

static int parse_excellon_directory(const char *dir, CamBuffer *items,
                                    size_t *out_count, size_t *out_hits,
                                    size_t *out_errors, size_t *out_warnings,
                                    size_t *out_hard_errors) {
  FsDirectoryListing listing = {0};
  if (!items || !out_count || !out_hits || !out_errors ||
      !out_warnings || !out_hard_errors ||
      fs_list_directory(dir, &listing) != FS_OK)
    return 0;
  size_t count = 0, hits = 0, errors = 0, warnings = 0,
         hard_errors = 0;
  for (size_t i = 0; i < listing.count; ++i) {
    const char *name = listing.entries[i].name;
    if (!listing.entries[i].is_regular_file ||
        (!has_extension(name, ".drl") && !has_extension(name, ".xln")))
      continue;
    char path[FS_PATH_MAX], hash[65];
    if (fs_path_join(path, sizeof(path), dir, name) != FS_OK ||
        fs_sha256_file_hex(path, hash) != FS_OK) {
      fs_free_directory_listing(&listing);
      return 0;
    }
    Arena arena;
    arena_init(&arena, 65536u);
    ExcFile file = {0};
    ExcStatus status = exc_parse_path(&arena, path, &file);
    int first = count == 0u;
    int ok = (first || buffer_append(items, ",")) &&
             buffer_append(items, "{\"name\":") &&
             buffer_json_string(items, name) &&
             buffer_append(items, ",\"sha256\":") &&
             buffer_json_string(items, hash) &&
             buffer_printf(items,
                 ",\"status\":%d,\"tools\":%zu,\"hits\":%zu,\"errors\":%zu,\"warnings\":%zu}",
                 (int)status, file.tool_count, file.hit_count,
                 file.error_count, file.warning_count);
    arena_destroy(&arena);
    if (!ok) {
      fs_free_directory_listing(&listing);
      return 0;
    }
    hits += file.hit_count;
    errors += file.error_count;
    warnings += file.warning_count;
    if (status != EXC_OK && status != EXC_ERR_CONTENT)
      ++hard_errors;
    ++count;
  }
  fs_free_directory_listing(&listing);
  *out_count = count;
  *out_hits = hits;
  *out_errors = errors;
  *out_warnings = warnings;
  *out_hard_errors = hard_errors;
  return 1;
}

static int write_report(const char *report_path, const char *board_path,
                        const char *kicad_cli, int gerber_exit, int drill_exit,
                        size_t pad_drills, size_t via_drills,
                        size_t gerber_count, size_t gerber_objects,
                        size_t gerber_issues, size_t gerber_unsupported,
                        size_t drill_count, size_t drill_hits,
                        size_t drill_errors, size_t drill_warnings,
                        size_t hard_parse_errors,
                        const CamBuffer *gerber_items,
                        const CamBuffer *drill_items) {
  CamBuffer b = {0};
  char board_hash[65] = {0}, cli_hash[65] = {0};
  const char *result = (gerber_exit || drill_exit || hard_parse_errors)
                           ? "FAIL" : "UNVERIFIED";
  int ok = fs_sha256_file_hex(board_path, board_hash) == FS_OK &&
      fs_sha256_file_hex(kicad_cli, cli_hash) == FS_OK &&
      buffer_append(&b, "{\n  \"schema\":\"copper.cam-readback.v1\",\n  \"result\":") &&
      buffer_json_string(&b, result) &&
      buffer_append(&b, ",\n  \"board\":{\"path\":") &&
      buffer_json_string(&b, board_path) &&
      buffer_append(&b, ",\"sha256\":") && buffer_json_string(&b, board_hash) &&
      buffer_append(&b, "},\n  \"kicad_cli\":{\"path\":") &&
      buffer_json_string(&b, kicad_cli) &&
      buffer_append(&b, ",\"sha256\":") && buffer_json_string(&b, cli_hash) &&
      buffer_append(&b, "},\n  \"board_details\":{") &&
      buffer_printf(&b, "\"drilled_pads\":%zu,\"drilled_vias\":%zu},\n  \"export\":{\"gerbers_exit\":%d,\"drill_exit\":%d,\"hard_parse_errors\":%zu},\n  \"gerber\":{\"files\":%zu,\"objects\":%zu,\"issues\":%zu,\"unsupported\":%zu,\"items\":[",
          pad_drills, via_drills, gerber_exit, drill_exit, hard_parse_errors, gerber_count,
          gerber_objects, gerber_issues, gerber_unsupported) &&
      buffer_append(&b, gerber_items && gerber_items->data ? gerber_items->data : "") &&
      buffer_printf(&b, "]},\n  \"excellon\":{\"files\":%zu,\"hits\":%zu,\"errors\":%zu,\"warnings\":%zu,\"items\":[",
          drill_count, drill_hits, drill_errors, drill_warnings) &&
      buffer_append(&b, drill_items && drill_items->data ? drill_items->data : "") &&
      buffer_append(&b,
          "]},\n  \"parity\":{\"status\":\"NOT_IMPLEMENTED\",\"scope\":\"Syntactic readback only; no Gerber dark/clear Boolean composition or board-to-CAM geometry comparison is claimed.\"},\n  \"policy\":\"CAM export and parser success remain UNVERIFIED until geometry parity, drill-to-pad/via correspondence, and fabrication-domain coverage are independently checked.\"\n}\n");
  if (ok)
    ok = fs_write_file_atomic_exclusive(report_path, b.data, b.length) == FS_OK;
  free(b.data);
  return ok;
}

int wb_cam_export_readback(const char *board_path, const char *kicad_cli,
                           const char *output_root, const char *report_path) {
  if (!board_path || !kicad_cli || !output_root || !report_path ||
      !fs_file_exists(board_path) || !fs_is_executable(kicad_cli))
    return 2;
  char gerber_dir[FS_PATH_MAX], drill_dir[FS_PATH_MAX];
  if (fs_create_directory(output_root) != FS_OK ||
      fs_path_join(gerber_dir, sizeof(gerber_dir), output_root, "gerbers") != FS_OK ||
      fs_path_join(drill_dir, sizeof(drill_dir), output_root, "drill") != FS_OK ||
      fs_create_directory(gerber_dir) != FS_OK ||
      fs_create_directory(drill_dir) != FS_OK)
    return 2;

  const char *const gerber_args[] = {
      kicad_cli, "pcb", "export", "gerbers", "--output", gerber_dir,
      "--no-protel-ext", "--precision", "6", board_path, NULL};
  const char *const drill_args[] = {
      kicad_cli, "pcb", "export", "drill", "--output", drill_dir,
      "--format", "excellon", "--drill-origin", "absolute",
      "--excellon-units", "mm", "--excellon-zeros-format", "decimal",
      board_path, NULL};
  int gerber_exit = cam_spawn(kicad_cli, gerber_args);
  int drill_exit = cam_spawn(kicad_cli, drill_args);

  Arena arena;
  arena_init(&arena, 131072u);
  Board board;
  BoardDiag diag;
  size_t pad_drills = 0, via_drills = 0;
  int board_loaded = 0;
  if (board_load_kicad(board_path, &arena, &board, &diag) == BOARD_OK) {
    board_loaded = 1;
    for (size_t i = 0; i < board.pad_count; ++i)
      if (board.pads[i].drill.x > 0 || board.pads[i].drill.y > 0)
        ++pad_drills;
    for (size_t i = 0; i < board.via_count; ++i)
      if (board.vias[i].drill > 0)
        ++via_drills;
  }
  arena_destroy(&arena);

  CamBuffer gerber_items = {0}, drill_items = {0};
  size_t gerber_count = 0, gerber_objects = 0, gerber_issues = 0,
         gerber_unsupported = 0, gerber_hard_errors = 0, drill_count = 0,
         drill_hits = 0, drill_errors = 0, drill_warnings = 0,
         drill_hard_errors = 0;
  int parsed = parse_gerber_directory(gerber_dir, &gerber_items, &gerber_count,
                                      &gerber_objects, &gerber_issues,
                                      &gerber_unsupported, &gerber_hard_errors) &&
               parse_excellon_directory(drill_dir, &drill_items, &drill_count,
                                        &drill_hits, &drill_errors,
                                        &drill_warnings, &drill_hard_errors);
  if (!parsed) {
    puts("CAM output enumeration or parser setup failed; stage remains blocked.");
    free(gerber_items.data);
    free(drill_items.data);
    return 2;
  }
  if (!write_report(report_path, board_path, kicad_cli,
                    gerber_exit, drill_exit, pad_drills, via_drills,
                    gerber_count, gerber_objects, gerber_issues,
                    gerber_unsupported, drill_count, drill_hits,
                    drill_errors, drill_warnings,
                    gerber_hard_errors + drill_hard_errors + (board_loaded ? 0u : 1u),
                    &gerber_items, &drill_items)) {
    free(gerber_items.data);
    free(drill_items.data);
    return 2;
  }
  free(gerber_items.data);
  free(drill_items.data);

  printf("CAM readback: %zu Gerbers / %zu objects / %zu parser issues; "
         "%zu Excellon files / %zu drill hits.\n",
         gerber_count, gerber_objects, gerber_issues, drill_count, drill_hits);
  if (gerber_exit || drill_exit || gerber_hard_errors ||
      drill_hard_errors || !board_loaded)
    return 1;
  if (!gerber_count || ((pad_drills || via_drills) && !drill_count) ||
      gerber_issues || gerber_unsupported || drill_errors ||
      gerber_count == 0u || drill_count == 0u || drill_warnings)
    puts("CAM syntax/coverage incomplete; result UNVERIFIED.");
  else
    puts("CAM syntax parsed, but geometry parity is not implemented; result UNVERIFIED.");
  return 2;
}
