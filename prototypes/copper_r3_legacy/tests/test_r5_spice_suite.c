#include "arena.h"
#include "copper_spice.h"
#include "filesystem.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *copper_strerror(int errnum, char *buf, size_t buf_size) {
  if (buf == NULL || buf_size == 0u) {
    return "";
  }
  buf[0] = '\0';
#if defined(_WIN32)
  if (strerror_s(buf, buf_size, errnum) != 0 || buf[0] == '\0') {
    (void)snprintf(buf, buf_size, "errno %d", errnum);
  }
#else
  const char *msg = strerror(errnum);
  (void)snprintf(buf, buf_size, "%s", msg != NULL ? msg : "unknown error");
#endif
  return buf;
}

#ifndef COPPER_TEST_SOURCE_DIR
#define COPPER_TEST_SOURCE_DIR "."
#endif

#define R5_DECK_COUNT 13u
#define R5_MAX_DECK_BYTES (1024u * 1024u)
#define R5_MAX_NODE_NAME 63u

typedef struct {
  char node[R5_MAX_NODE_NAME + 1u];
  double expected_v;
  double tolerance_v;
} R5Expectation;

typedef struct {
  char deck[96];
  char node[R5_MAX_NODE_NAME + 1u];
  double expected_v;
  double actual_v;
  double absolute_error_v;
  double relative_error;
  double tolerance_v;
  bool pass;
} R5DeckResult;

static bool read_file(const char *path, char **out_text, size_t *out_size) {
  void *raw = NULL;
  size_t length = 0u;
  if (fs_read_file(path, &raw, &length) != FS_OK || !raw ||
      length > R5_MAX_DECK_BYTES) {
    free(raw);
    return false;
  }
  char *buffer = (char *)malloc(length + 1u);
  if (!buffer) {
    free(raw);
    return false;
  }
  memcpy(buffer, raw, length);
  buffer[length] = '\0';
  free(raw);
  *out_text = buffer;
  *out_size = length;
  return true;
}

static const char *skip_space(const char *cursor) {
  while (*cursor && isspace((unsigned char)*cursor))
    ++cursor;
  return cursor;
}

static bool parse_named_token(const char **cursor, const char *key, char *value,
                              size_t value_capacity) {
  const char *p = skip_space(*cursor);
  size_t key_length = strlen(key);
  if (strncmp(p, key, key_length) != 0)
    return false;
  p += key_length;
  const char *start = p;
  while (*p && !isspace((unsigned char)*p))
    ++p;
  size_t length = (size_t)(p - start);
  if (length == 0u || length >= value_capacity)
    return false;
  memcpy(value, start, length);
  value[length] = '\0';
  *cursor = p;
  return true;
}

static bool parse_named_double(const char **cursor, const char *key,
                               double *value) {
  char token[96];
  if (!parse_named_token(cursor, key, token, sizeof(token)))
    return false;
  errno = 0;
  char *end = NULL;
  double parsed = strtod(token, &end);
  if (errno == ERANGE || end == token || *end != '\0' || !isfinite(parsed))
    return false;
  *value = parsed;
  return true;
}

static bool parse_expectation(const char *text, R5Expectation *out) {
  const char *line = text;
  while (*line) {
    const char *end = strchr(line, '\n');
    size_t length = end ? (size_t)(end - line) : strlen(line);
    static const char prefix[] = "* COPPER_R5_EXPECT";
    if (length >= sizeof(prefix) - 1u &&
        memcmp(line, prefix, sizeof(prefix) - 1u) == 0) {
      char local[256];
      if (length >= sizeof(local))
        return false;
      memcpy(local, line, length);
      local[length] = '\0';
      const char *cursor = local + sizeof(prefix) - 1u;
      char node[R5_MAX_NODE_NAME + 1u];
      double expected = 0.0;
      double tolerance = 0.0;
      if (!parse_named_token(&cursor, "node=", node, sizeof(node)) ||
          !parse_named_double(&cursor, "value=", &expected) ||
          !parse_named_double(&cursor, "abs_tol=", &tolerance) ||
          *skip_space(cursor) != '\0' || tolerance < 0.0)
        return false;
      (void)memcpy(out->node, node, strlen(node) + 1u);
      out->expected_v = expected;
      out->tolerance_v = tolerance;
      return true;
    }
    if (!end)
      break;
    line = end + 1;
  }
  return false;
}

static bool equal_ci(const char *a, const char *b) {
  if (!a || !b)
    return false;
  while (*a && *b) {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
      return false;
    ++a;
    ++b;
  }
  return *a == '\0' && *b == '\0';
}

static bool execute_deck(const char *deck_path, R5DeckResult *result) {
  char *text = NULL;
  size_t text_size = 0u;
  if (!read_file(deck_path, &text, &text_size)) {
    fprintf(stderr, "R5 SPICE: cannot read deck %s\n", deck_path);
    return false;
  }
  R5Expectation expectation;
  memset(&expectation, 0, sizeof(expectation));
  if (!parse_expectation(text, &expectation)) {
    fprintf(stderr, "R5 SPICE: malformed/missing expectation in %s\n",
            deck_path);
    free(text);
    return false;
  }

  Arena parse_arena, result_arena;
  arena_init(&parse_arena, 1024u * 1024u);
  arena_init(&result_arena, 1024u * 1024u);
  CspNetlist netlist;
  memset(&netlist, 0, sizeof(netlist));
  size_t error_line = 0u;
  CspStatus parsed = csp_parse(&parse_arena, text, &netlist, &error_line);
  if (parsed != CSP_OK) {
    fprintf(stderr, "R5 SPICE: parse failed for %s at line %zu: %s\n",
            deck_path, error_line, csp_status_name(parsed));
    free(text);
    arena_destroy(&result_arena);
    arena_destroy(&parse_arena);
    return false;
  }

  size_t node_id = 0u;
  bool node_found = false;
  for (size_t i = 0u; i < netlist.node_count; ++i) {
    if (equal_ci(netlist.node_names[i], expectation.node)) {
      node_id = i + 1u;
      node_found = true;
      break;
    }
  }
  if (!node_found) {
    fprintf(stderr, "R5 SPICE: expected node %s not present in %s\n",
            expectation.node, deck_path);
    free(text);
    arena_destroy(&result_arena);
    arena_destroy(&parse_arena);
    return false;
  }

  CspAnalysisResult analysis;
  memset(&analysis, 0, sizeof(analysis));
  CspStatus ran = csp_run_analysis(&result_arena, &netlist, &analysis);
  if (ran != CSP_OK || analysis.kind != CSP_ANALYSIS_OP ||
      !analysis.data.op.converged ||
      node_id >= analysis.data.op.node_voltage_count) {
    fprintf(stderr, "R5 SPICE: analysis failed for %s: status=%s kind=%d\n",
            deck_path, csp_status_name(ran), (int)analysis.kind);
    free(text);
    arena_destroy(&result_arena);
    arena_destroy(&parse_arena);
    return false;
  }

  double actual = analysis.data.op.node_voltages_v[node_id];
  double error = fabs(actual - expectation.expected_v);
  double scale = fmax(fabs(expectation.expected_v), 1.0e-12);
  result->expected_v = expectation.expected_v;
  result->actual_v = actual;
  result->absolute_error_v = error;
  result->relative_error = error / scale;
  result->tolerance_v = expectation.tolerance_v;
  result->pass = isfinite(actual) && error <= expectation.tolerance_v;
  (void)snprintf(result->node, sizeof(result->node), "%s", expectation.node);

  free(text);
  arena_destroy(&result_arena);
  arena_destroy(&parse_arena);
  return true;
}

static bool write_json(const char *path, const R5DeckResult *results,
                       size_t count, size_t passed) {
  const size_t capacity = 32768u;
  char *buffer = (char *)calloc(capacity, 1u);
  if (!buffer)
    return false;
  size_t used = 0u;
  int n = snprintf(buffer, capacity,
                   "{\n  \"schema\":\"copper.r5.spice-native-suite\",\n"
                   "  \"schema_version\":1,\n  \"suite_count\":%zu,\n"
                   "  \"passed\":%zu,\n  \"failed\":%zu,\n  \"results\":[\n",
                   count, passed, count - passed);
  if (n < 0 || (size_t)n >= capacity) {
    free(buffer);
    return false;
  }
  used = (size_t)n;
  for (size_t i = 0u; i < count; ++i) {
    n = snprintf(buffer + used, capacity - used,
                 "    {\"deck\":\"%s\",\"node\":\"%s\","
                 "\"expected_v\":%.17g,\"actual_v\":%.17g,"
                 "\"absolute_error_v\":%.17g,\"relative_error\":%.17g,"
                 "\"absolute_tolerance_v\":%.17g,\"status\":\"%s\"}%s\n",
                 results[i].deck, results[i].node, results[i].expected_v,
                 results[i].actual_v, results[i].absolute_error_v,
                 results[i].relative_error, results[i].tolerance_v,
                 results[i].pass ? "PASS" : "FAIL", i + 1u < count ? "," : "");
    if (n < 0 || (size_t)n >= capacity - used) {
      free(buffer);
      return false;
    }
    used += (size_t)n;
  }
  n = snprintf(buffer + used, capacity - used, "  ]\n}\n");
  if (n < 0 || (size_t)n >= capacity - used) {
    free(buffer);
    return false;
  }
  used += (size_t)n;
  FsStatus status = fs_write_file_atomic_replace(path, buffer, used);
  free(buffer);
  return status == FS_OK;
}

int main(int argc, char **argv) {
  const char *json_path = NULL;
  if (argc == 3 && strcmp(argv[1], "--json") == 0)
    json_path = argv[2];
  else if (argc != 1) {
    fprintf(stderr, "Usage: %s [--json OUTPUT.json]\n", argv[0]);
    return 64;
  }

  static const char *const decks[R5_DECK_COUNT] = {"01_voltage_divider.cir",
                                                   "02_loaded_divider.cir",
                                                   "03_current_source.cir",
                                                   "04_parallel_network.cir",
                                                   "05_capacitor_open_dc.cir",
                                                   "06_inductor_short_dc.cir",
                                                   "07_vcvs.cir",
                                                   "08_vccs.cir",
                                                   "09_cccs.cir",
                                                   "10_ccvs.cir",
                                                   "11_diode_clamp.cir",
                                                   "12_npn_common_emitter.cir",
                                                   "13_nmos_switch.cir"};
  R5DeckResult results[R5_DECK_COUNT];
  memset(results, 0, sizeof(results));
  size_t passed = 0u;
  char suite_dir[1024];
  int path_length =
      snprintf(suite_dir, sizeof(suite_dir), "%s/tests/ngspice/r5_decks",
               COPPER_TEST_SOURCE_DIR);
  if (path_length < 0 || (size_t)path_length >= sizeof(suite_dir)) {
    fprintf(stderr, "R5 SPICE: suite path too long\n");
    return 2;
  }

  for (size_t i = 0u; i < R5_DECK_COUNT; ++i) {
    char path[1200];
    int n = snprintf(path, sizeof(path), "%s/%s", suite_dir, decks[i]);
    if (n < 0 || (size_t)n >= sizeof(path))
      return 2;
    (void)snprintf(results[i].deck, sizeof(results[i].deck), "%s", decks[i]);
    if (!execute_deck(path, &results[i]))
      return 1;
    if (results[i].pass)
      ++passed;
    printf("%-30s %-8s expected=% .9gV actual=% .9gV abs_error=%.3gV\n",
           decks[i], results[i].pass ? "PASS" : "FAIL", results[i].expected_v,
           results[i].actual_v, results[i].absolute_error_v);
  }
  printf("R5 native SPICE suite: %zu/%u passed\n", passed, R5_DECK_COUNT);
  if (json_path && !write_json(json_path, results, R5_DECK_COUNT, passed)) {
    char err_buf[256];
    fprintf(stderr, "R5 SPICE: could not write %s: %s\n", json_path,
            copper_strerror(errno, err_buf, sizeof(err_buf)));
    return 2;
  }
  return passed == R5_DECK_COUNT ? 0 : 1;
}
