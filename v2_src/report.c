#include "report.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void report_init(CopperReport *r, Arena *arena, size_t capacity) {
  if (!r)
    return;
  memset(r, 0, sizeof(*r));
  r->capacity = capacity;
  if (arena && capacity)
    r->findings = (ReportFinding *)arena_alloc_array(
        arena, sizeof(ReportFinding), capacity);
  if (!r->findings)
    r->capacity = 0;
}
bool report_add(CopperReport *r, const ReportFinding *f) {
  if (!r || !f || r->count >= r->capacity)
    return false;
  ReportFinding stored = *f;
  if (!stored.reason_code) {
    switch (stored.status) {
    case REPORT_PASS:
      stored.reason_code = "CHECK_PASSED";
      break;
    case REPORT_FAIL:
      stored.reason_code = "RULE_VIOLATION";
      break;
    case REPORT_NOT_APPLICABLE:
      stored.reason_code = "NO_ELIGIBLE_OBJECTS";
      break;
    case REPORT_INVALID_INPUT:
      stored.reason_code = "INVALID_INPUT";
      break;
    case REPORT_UNVERIFIED:
    default:
      stored.reason_code = "MODEL_COVERAGE_GAP";
      break;
    }
  }
  if (stored.status == REPORT_FAIL || stored.status == REPORT_INVALID_INPUT)
    stored.severity = REPORT_SEVERITY_ERROR;
  else if (stored.status == REPORT_UNVERIFIED ||
           stored.status == REPORT_NOT_APPLICABLE)
    stored.severity = REPORT_SEVERITY_WARNING;
  r->findings[r->count++] = stored;
  switch (stored.status) {
  case REPORT_PASS:
    ++r->pass_count;
    break;
  case REPORT_FAIL:
    ++r->fail_count;
    break;
  case REPORT_UNVERIFIED:
    ++r->unverified_count;
    break;
  case REPORT_NOT_APPLICABLE:
    ++r->not_applicable_count;
    break;
  case REPORT_INVALID_INPUT:
    ++r->invalid_input_count;
    break;
  }
  if (stored.severity == REPORT_SEVERITY_WARNING)
    ++r->warning_count;
  return true;
}
ReportStatus report_overall(const CopperReport *r) {
  if (!r)
    return REPORT_UNVERIFIED;
  /* A known engineering violation takes precedence over unrelated missing
   * coverage. Invalid input blocks approval but does not hide a known FAIL. */
  if (r->fail_count)
    return REPORT_FAIL;
  if (r->invalid_input_count)
    return REPORT_INVALID_INPUT;
  if (r->unverified_count)
    return REPORT_UNVERIFIED;
  if (r->pass_count)
    return REPORT_PASS;
  if (r->not_applicable_count)
    return REPORT_NOT_APPLICABLE;
  return REPORT_UNVERIFIED;
}
const char *report_status_name(ReportStatus s) {
  switch (s) {
  case REPORT_PASS:
    return "PASS";
  case REPORT_FAIL:
    return "FAIL";
  case REPORT_UNVERIFIED:
    return "UNVERIFIED";
  case REPORT_NOT_APPLICABLE:
    return "NOT_APPLICABLE";
  case REPORT_INVALID_INPUT:
    return "INVALID_INPUT";
  default:
    return "INVALID_STATUS";
  }
}
static size_t append(char *out, size_t cap, size_t used, const char *fmt, ...) {
  if (used >= cap)
    return used;
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(out + used, cap - used, fmt, ap);
  va_end(ap);
  if (n < 0)
    return used;
  return used + (size_t)n;
}
static size_t append_nm_mm(char *out, size_t cap, size_t used, G2Nm nm) {
  uint64_t magnitude = nm < 0 ? (uint64_t)0 - (uint64_t)nm : (uint64_t)nm;
  return append(out, cap, used, "%s%llu.%06llu", nm < 0 ? "-" : "",
                (unsigned long long)(magnitude / UINT64_C(1000000)),
                (unsigned long long)(magnitude % UINT64_C(1000000)));
}
size_t report_format_text(const CopperReport *r, const char *board_path,
                          char *out, size_t cap) {
  if (!r || !out || cap == 0)
    return 0;
  size_t n = 0;
  out[0] = '\0';
  n = append(out, cap, n,
             "COPPER ENGINEERING / DFM REPORT\nBoard: %s\nVerdict: %s\n"
             "PASS: %zu  FAIL: %zu  UNVERIFIED: %zu  NOT_APPLICABLE: %zu  "
             "INVALID_INPUT: %zu  WARNINGS: %zu\n\n",
             board_path ? board_path : "(unknown)",
             report_status_name(report_overall(r)), r->pass_count,
             r->fail_count, r->unverified_count, r->not_applicable_count,
             r->invalid_input_count, r->warning_count);
  if (r->count != 0u) {
    n = append(out, cap, n, "REASON COUNTS:\n");
    const char *last_reason = NULL;
    for (size_t emitted = 0; emitted < r->count && n < cap; ++emitted) {
      const char *next_reason = NULL;
      for (size_t i = 0; i < r->count; ++i) {
        const char *candidate = r->findings[i].reason_code
                                    ? r->findings[i].reason_code
                                    : "UNSPECIFIED_REASON";
        if (last_reason && strcmp(candidate, last_reason) <= 0)
          continue;
        if (!next_reason || strcmp(candidate, next_reason) < 0)
          next_reason = candidate;
      }
      if (!next_reason)
        break;
      size_t reason_count = 0;
      for (size_t i = 0; i < r->count; ++i) {
        const char *candidate = r->findings[i].reason_code
                                    ? r->findings[i].reason_code
                                    : "UNSPECIFIED_REASON";
        if (strcmp(candidate, next_reason) == 0)
          ++reason_count;
      }
      n = append(out, cap, n, "  %s: %zu\n", next_reason, reason_count);
      last_reason = next_reason;
    }
    n = append(out, cap, n, "\n");
  }
  for (size_t i = 0; i < r->count && n < cap; ++i) {
    const ReportFinding *f = &r->findings[i];
    n = append(out, cap, n, "[%s] %s / %s", report_status_name(f->status),
               f->rule_id ? f->rule_id : "NO_RULE",
               f->object ? f->object : "board");
    if (f->reason_code)
      n = append(out, cap, n, " reason=%s", f->reason_code);
    if (f->object_index != SIZE_MAX)
      n = append(out, cap, n, " #%zu", f->object_index);
    if (f->has_location) {
      n = append(out, cap, n, " @ (");
      n = append_nm_mm(out, cap, n, f->location.x);
      n = append(out, cap, n, ", ");
      n = append_nm_mm(out, cap, n, f->location.y);
      n = append(out, cap, n, ") mm");
    }
    if (f->has_measurement) {
      n = append(out, cap, n, " measured ");
      n = append_nm_mm(out, cap, n, f->measured_nm);
      n = append(out, cap, n, " mm / limit ");
      n = append_nm_mm(out, cap, n, f->limit_nm);
      n = append(out, cap, n, " mm");
    }
    if (f->detail)
      n = append(out, cap, n, "\n  %s", f->detail);
    if (f->source_url)
      n = append(out, cap, n, "\n  Source: %s", f->source_url);
    if (f->retrieved)
      n = append(out, cap, n, " (retrieved %s)", f->retrieved);
    n = append(out, cap, n, "\n\n");
  }
  if (n >= cap)
    out[cap - 1] = '\0';
  return n;
}

typedef struct ReportBuffer {
  char *data;
  size_t length;
  size_t capacity;
  bool failed;
} ReportBuffer;
static bool rb_reserve(ReportBuffer *b, size_t extra) {
  if (extra > SIZE_MAX - b->length - 1u)
    return false;
  size_t need = b->length + extra + 1u;
  if (need <= b->capacity)
    return true;
  size_t cap = b->capacity ? b->capacity : 512u;
  while (cap < need) {
    if (cap > SIZE_MAX / 2u) {
      cap = need;
      break;
    }
    cap *= 2u;
  }
  char *grown = (char *)realloc(b->data, cap);
  if (!grown)
    return false;
  b->data = grown;
  b->capacity = cap;
  return true;
}
static void rb_bytes(ReportBuffer *b, const char *s, size_t n) {
  if (!b || !s || b->failed)
    return;
  if (!rb_reserve(b, n)) {
    b->failed = true;
    return;
  }
  memcpy(b->data + b->length, s, n);
  b->length += n;
  b->data[b->length] = '\0';
}
static void rb_text(ReportBuffer *b, const char *s) {
  if (!s)
    s = "";
  rb_bytes(b, s, strlen(s));
}
static void rb_fmt(ReportBuffer *b, const char *fmt, ...) {
  va_list ap, copy;
  va_start(ap, fmt);
  va_copy(copy, ap);
  int n = vsnprintf(NULL, 0, fmt, copy);
  va_end(copy);
  if (n < 0 || !rb_reserve(b, (size_t)n)) {
    b->failed = true;
    va_end(ap);
    return;
  }
  (void)vsnprintf(b->data + b->length, b->capacity - b->length, fmt, ap);
  va_end(ap);
  b->length += (size_t)n;
}
static void rb_json_string(ReportBuffer *b, const char *s) {
  if (!s)
    s = "";
  rb_text(b, "\"");
  for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
    char temp[7];
    switch (*p) {
    case '"':
      rb_text(b, "\\\"");
      break;
    case '\\':
      rb_text(b, "\\\\");
      break;
    case '\b':
      rb_text(b, "\\b");
      break;
    case '\f':
      rb_text(b, "\\f");
      break;
    case '\n':
      rb_text(b, "\\n");
      break;
    case '\r':
      rb_text(b, "\\r");
      break;
    case '\t':
      rb_text(b, "\\t");
      break;
    default:
      if (*p < 0x20) {
        (void)snprintf(temp, sizeof(temp), "\\u%04x", (unsigned)*p);
        rb_text(b, temp);
      } else
        rb_bytes(b, (const char *)p, 1);
      break;
    }
  }
  rb_text(b, "\"");
}

static void rb_nullable_json_string(ReportBuffer *b, const char *s) {
  if (s)
    rb_json_string(b, s);
  else
    rb_text(b, "null");
}
void diagnostic_report_init(CopperDiagnosticReport *r, Arena *arena,
                            size_t capacity) {
  if (!r)
    return;
  memset(r, 0, sizeof(*r));
  r->capacity = capacity;
  if (arena && capacity)
    r->items = (CopperDiagnostic *)arena_alloc_array(arena, sizeof(*r->items),
                                                     capacity);
  if (capacity && !r->items)
    r->capacity = 0;
}
bool diagnostic_report_add(CopperDiagnosticReport *r,
                           const CopperDiagnostic *d) {
  if (!r || !d || r->count >= r->capacity)
    return false;
  r->items[r->count++] = *d;
  switch (d->severity) {
  case DIAG_INFO:
    ++r->info_count;
    break;
  case DIAG_WARNING:
    ++r->warning_count;
    break;
  case DIAG_ERROR:
    ++r->error_count;
    break;
  case DIAG_UNVERIFIED:
    ++r->unverified_count;
    break;
  }
  return true;
}
const char *diagnostic_severity_name(DiagnosticSeverity s) {
  switch (s) {
  case DIAG_INFO:
    return "INFO";
  case DIAG_WARNING:
    return "WARNING";
  case DIAG_ERROR:
    return "ERROR";
  case DIAG_UNVERIFIED:
    return "UNVERIFIED";
  default:
    return "UNKNOWN";
  }
}

static const char *report_severity_name(ReportFindingSeverity severity) {
  switch (severity) {
  case REPORT_SEVERITY_INFO:
    return "INFO";
  case REPORT_SEVERITY_WARNING:
    return "WARNING";
  case REPORT_SEVERITY_ERROR:
    return "ERROR";
  default:
    return "UNKNOWN";
  }
}

char *report_to_json(const CopperReport *r, size_t *out_length) {
  ReportBuffer b = {0};
  if (out_length)
    *out_length = 0;
  if (!r)
    return NULL;
  rb_text(&b, "{\"schema\":\"copper.engineering-findings\",\"schema_version\":"
              "3,\"summary\":{");
  rb_fmt(&b,
         "\"verdict\":\"%s\",\"pass\":%zu,\"fail\":%zu,\"unverified\":%zu,"
         "\"not_applicable\":%zu,\"invalid_input\":%zu,\"warnings\":%zu,"
         "\"reason_counts\":[",
         report_status_name(report_overall(r)), r->pass_count, r->fail_count,
         r->unverified_count, r->not_applicable_count, r->invalid_input_count,
         r->warning_count);
  const char *last_reason = NULL;
  bool first_reason = true;
  for (size_t emitted = 0; emitted < r->count; ++emitted) {
    const char *next_reason = NULL;
    for (size_t i = 0; i < r->count; ++i) {
      const char *candidate = r->findings[i].reason_code
                                  ? r->findings[i].reason_code
                                  : "UNSPECIFIED_REASON";
      if (last_reason && strcmp(candidate, last_reason) <= 0)
        continue;
      if (!next_reason || strcmp(candidate, next_reason) < 0)
        next_reason = candidate;
    }
    if (!next_reason)
      break;
    size_t reason_count = 0;
    for (size_t i = 0; i < r->count; ++i) {
      const char *candidate = r->findings[i].reason_code
                                  ? r->findings[i].reason_code
                                  : "UNSPECIFIED_REASON";
      if (strcmp(candidate, next_reason) == 0)
        ++reason_count;
    }
    if (!first_reason)
      rb_text(&b, ",");
    rb_text(&b, "{\"reason_code\":");
    rb_json_string(&b, next_reason);
    rb_fmt(&b, ",\"count\":%zu}", reason_count);
    first_reason = false;
    last_reason = next_reason;
  }
  rb_text(&b, "]},\"findings\":[");
  for (size_t i = 0; i < r->count; ++i) {
    const ReportFinding *f = &r->findings[i];
    if (i)
      rb_text(&b, ",");
    rb_text(&b, "{\"status\":");
    rb_json_string(&b, report_status_name(f->status));
    rb_text(&b, ",\"severity\":");
    rb_json_string(&b, report_severity_name(f->severity));
    rb_text(&b, ",\"reason_code\":");
    rb_json_string(&b, f->reason_code);
    rb_text(&b, ",\"rule_id\":");
    rb_json_string(&b, f->rule_id);
    rb_text(&b, ",\"kind\":");
    rb_json_string(&b, f->kind);
    rb_text(&b, ",\"subject\":");
    rb_json_string(&b, f->object);
    rb_text(&b, ",\"object_index\":");
    if (f->object_index == SIZE_MAX)
      rb_text(&b, "null");

    else
      rb_fmt(&b, "%zu", f->object_index);
    rb_fmt(&b, ",\"has_location\":%s", f->has_location ? "true" : "false");
    if (f->has_location)
      rb_fmt(&b, ",\"x_nm\":%lld,\"y_nm\":%lld", (long long)f->location.x,
             (long long)f->location.y);
    rb_text(&b, ",\"object_uuid_a\":");
    rb_nullable_json_string(&b, f->object_uuid_a);
    rb_text(&b, ",\"object_uuid_b\":");
    rb_nullable_json_string(&b, f->object_uuid_b);
    rb_text(&b, ",\"layer\":");
    rb_nullable_json_string(&b, f->layer);
    rb_text(&b, ",\"net_a\":");
    rb_nullable_json_string(&b, f->net_a);
    rb_text(&b, ",\"net_b\":");
    rb_nullable_json_string(&b, f->net_b);
    rb_fmt(&b, ",\"has_measurement\":%s",
           f->has_measurement ? "true" : "false");
    if (f->has_measurement)
      rb_fmt(&b, ",\"measured_nm\":%lld,\"limit_nm\":%lld",
             (long long)f->measured_nm, (long long)f->limit_nm);
    rb_text(&b, ",\"detail\":");
    rb_json_string(&b, f->detail);
    rb_text(&b, "}");
  }
  rb_text(&b, "]}\n");
  if (b.failed) {
    free(b.data);
    return NULL;
  }
  if (!b.data) {
    b.data = (char *)malloc(1);
    if (!b.data)
      return NULL;
    b.data[0] = '\0';
  }
  if (out_length)
    *out_length = b.length;
  return b.data;
}

char *diagnostic_report_to_json(const CopperDiagnosticReport *r,
                                size_t *out_length) {
  ReportBuffer b = {0};
  if (out_length)
    *out_length = 0;
  if (!r)
    return NULL;
  rb_text(
      &b,
      "{\"schema\":\"copper.diagnostics\",\"schema_version\":2,\"summary\":{");
  rb_fmt(&b,
         "\"info\":%zu,\"warning\":%zu,\"error\":%zu,\"unverified\":%zu},"
         "\"diagnostics\":[",
         r->info_count, r->warning_count, r->error_count, r->unverified_count);
  for (size_t i = 0; i < r->count; ++i) {
    const CopperDiagnostic *d = &r->items[i];
    if (i)
      rb_text(&b, ",");
    rb_text(&b, "{\"severity\":");
    rb_json_string(&b, diagnostic_severity_name(d->severity));
    rb_text(&b, ",\"code\":");
    rb_json_string(&b, d->code);
    rb_text(&b, ",\"file\":");
    rb_json_string(&b, d->file);
    rb_text(&b, ",\"object\":");
    rb_json_string(&b, d->object);
    rb_text(&b, ",\"message\":");
    rb_json_string(&b, d->message);
    rb_fmt(&b, ",\"line\":%zu,\"column\":%zu,\"offset\":%zu}", d->line,
           d->column, d->offset);
  }
  rb_text(&b, "]}\n");
  if (b.failed) {
    free(b.data);
    return NULL;
  }
  if (!b.data) {
    b.data = (char *)malloc(1);
    if (!b.data)
      return NULL;
    b.data[0] = '\0';
  }
  if (out_length)
    *out_length = b.length;
  return b.data;
}
char *diagnostic_report_to_text(const CopperDiagnosticReport *r,
                                size_t *out_length) {
  ReportBuffer b = {0};
  if (out_length)
    *out_length = 0;
  if (!r)
    return NULL;
  rb_fmt(&b,
         "COPPER PROJECT IMPORT REPORT\nINFO: %zu  WARNING: %zu  ERROR: %zu  "
         "UNVERIFIED: %zu\n\n",
         r->info_count, r->warning_count, r->error_count, r->unverified_count);
  for (size_t i = 0; i < r->count; ++i) {
    const CopperDiagnostic *d = &r->items[i];
    rb_fmt(&b, "[%s] %s", diagnostic_severity_name(d->severity),
           d->code ? d->code : "GENERAL");
    if (d->file)
      rb_fmt(&b, " (%s)", d->file);
    if (d->object)
      rb_fmt(&b, " — %s", d->object);
    rb_fmt(&b, ": %s", d->message ? d->message : "");
    if (d->line)
      rb_fmt(&b, " [line %zu, column %zu]", d->line, d->column);
    rb_text(&b, "\n");
  }
  if (b.failed) {
    free(b.data);
    return NULL;
  }
  if (!b.data) {
    b.data = (char *)malloc(1);
    if (!b.data)
      return NULL;
    b.data[0] = '\0';
  }
  if (out_length)
    *out_length = b.length;
  return b.data;
}
