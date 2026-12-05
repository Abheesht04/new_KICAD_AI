#include "topology_json.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct TBuf {
  char *p;
  size_t n, cap;
  bool bad;
} TBuf;
static bool reserve(TBuf *b, size_t x) {
  if (x > SIZE_MAX - b->n - 1u)
    return false;
  size_t need = b->n + x + 1u;
  if (need <= b->cap)
    return true;
  size_t c = b->cap ? b->cap : 2048u;
  while (c < need) {
    if (c > SIZE_MAX / 2u) {
      c = need;
      break;
    }
    c *= 2u;
  }
  char *p = (char *)realloc(b->p, c);
  if (!p)
    return false;
  b->p = p;
  b->cap = c;
  return true;
}
static void raw(TBuf *b, const char *s) {
  if (!s)
    return;
  size_t n = strlen(s);
  if (!reserve(b, n)) {
    b->bad = true;
    return;
  }
  memcpy(b->p + b->n, s, n);
  b->n += n;
  b->p[b->n] = 0;
}
static void fmt(TBuf *b, const char *f, ...) {
  va_list a, c;
  va_start(a, f);
  va_copy(c, a);
  int n = vsnprintf(NULL, 0, f, c);
  va_end(c);
  if (n < 0 || !reserve(b, (size_t)n)) {
    b->bad = true;
    va_end(a);
    return;
  }
  vsnprintf(b->p + b->n, b->cap - b->n, f, a);
  va_end(a);
  b->n += (size_t)n;
}
static void str(TBuf *b, const char *s) {
  if (!s) {
    raw(b, "null");
    return;
  }
  raw(b, "\"");
  for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
    char q[7];
    switch (*p) {
    case '"':
      raw(b, "\\\"");
      break;
    case '\\':
      raw(b, "\\\\");
      break;
    case '\n':
      raw(b, "\\n");
      break;
    case '\r':
      raw(b, "\\r");
      break;
    case '\t':
      raw(b, "\\t");
      break;
    default:
      if (*p < 32) {
        snprintf(q, sizeof(q), "\\u%04x", (unsigned)*p);
        raw(b, q);
      } else {
        if (!reserve(b, 1)) {
          b->bad = true;
          return;
        }
        b->p[b->n++] = (char)*p;
        b->p[b->n] = 0;
      }
      break;
    }
  }
  raw(b, "\"");
}

static void optional_i64_json(TBuf *b, bool present, int64_t value) {
  if (present)
    fmt(b, "%lld", (long long)value);
  else
    raw(b, "null");
}

static void part_source_json(TBuf *b, const PartSource *source) {
  if (!source) {
    raw(b, "null");
    return;
  }
  raw(b, "{\"url\":");
  str(b, source->url);
  raw(b, ",\"document\":");
  str(b, source->document);
  raw(b, ",\"revision\":");
  str(b, source->revision);
  fmt(b, ",\"page\":%u,\"status\":", source->page);
  str(b, source->status == PART_SOURCE_VERIFIED ? "verified" : "unverified");
  raw(b, ",\"verified_by\":");
  str(b, source->verified_by);
  raw(b, ",\"verified_on\":");
  str(b, source->verified_on);
  raw(b, "}");
}

static void part_electrical_spec_json(TBuf *b,
                                      const CopperTopologyTerminal *terminal) {
  if (!terminal || !terminal->has_part_electrical_spec) {
    raw(b, "null");
    return;
  }
  const PartPinElectricalSpec *spec = &terminal->part_electrical_spec;
  raw(b, "{\"symbol_pin\":");
  str(b, spec->symbol_pin);
  fmt(b, ",\"symbol_unit\":%u,\"body_style\":%u,\"role\":", spec->symbol_unit,
      spec->body_style);
  str(b, part_pin_role_name(spec->role));
  raw(b, ",\"operating_min_uv\":");
  optional_i64_json(b, spec->has_operating_min_uv, spec->operating_min_uv);
  raw(b, ",\"operating_max_uv\":");
  optional_i64_json(b, spec->has_operating_max_uv, spec->operating_max_uv);
  raw(b, ",\"absolute_min_uv\":");
  optional_i64_json(b, spec->has_absolute_min_uv, spec->absolute_min_uv);
  raw(b, ",\"absolute_max_uv\":");
  optional_i64_json(b, spec->has_absolute_max_uv, spec->absolute_max_uv);
  raw(b, ",\"max_current_ua\":");
  optional_i64_json(b, spec->has_max_current_ua, spec->max_current_ua);
  raw(b, ",\"source\":");
  part_source_json(b, &spec->source);
  raw(b, "}");
}

char *copper_topology_json_to_string(const CopperTopology *t, size_t *outlen) {
  if (outlen)
    *outlen = 0;
  if (!t)
    return NULL;

  CopperTopologyStatus validation_status = copper_topology_validate(t);
  if (validation_status != COPPER_TOPOLOGY_OK &&
      validation_status != COPPER_TOPOLOGY_INCOMPLETE) {
    return NULL;
  }

  TBuf b = {0};
  raw(&b, "{\"schema\":\"copper.topology\","
          "\"schema_version\":1,\"status\":");
  str(&b, validation_status == COPPER_TOPOLOGY_OK ? "complete" : "incomplete");

  size_t connected = 0;
  size_t no_connect = 0;
  size_t unassigned = 0;

  for (size_t i = 0; i < t->terminal_count; ++i) {
    const CopperTopologyTerminal *term = &t->terminals[i];

    if (term->net_index != COPPER_TOPOLOGY_NO_NET) {
      ++connected;
    } else if (term->no_connect) {
      ++no_connect;
    } else {
      ++unassigned;
    }
  }

  /* Retain the old summary field as a compatibility count. */
  size_t unconnected = no_connect + unassigned;

  fmt(&b,
      ",\"summary\":{"
      "\"components\":%zu,"
      "\"terminals\":%zu,"
      "\"connected_terminals\":%zu,"
      "\"no_connect_terminals\":%zu,"
      "\"unassigned_terminals\":%zu,"
      "\"unconnected_terminals\":%zu,"
      "\"nets\":%zu,"
      "\"connections\":%zu,"
      "\"issues\":%zu},",
      t->component_count, t->terminal_count, connected, no_connect, unassigned,
      unconnected, t->net_count, t->connection_count, t->issue_count);

  raw(&b, "\"components\":[");
  for (size_t i = 0; i < t->component_count; i++) {
    const CopperTopologyComponent *c = &t->components[i];
    if (i)
      raw(&b, ",");
    raw(&b, "{\"uuid\":");
    str(&b, c->uuid);
    raw(&b, ",\"reference\":");
    str(&b, c->reference);
    raw(&b, ",\"value\":");
    str(&b, c->value);
    raw(&b, ",\"part_id\":");
    str(&b, c->part_id);
    raw(&b, ",\"lib_id\":");
    str(&b, c->lib_id);
    raw(&b, ",\"footprint\":");
    str(&b, c->footprint);
    raw(&b, ",\"pins\":[");
    for (size_t j = 0; j < c->terminal_count; j++) {
      const CopperTopologyTerminal *p = &t->terminals[c->first_terminal + j];
      if (j)
        raw(&b, ",");
      raw(&b, "{\"number\":");
      str(&b, p->number);
      raw(&b, ",\"name\":");
      str(&b, p->name);
      raw(&b, ",\"electrical_type\":");
      str(&b, p->electrical_type);
      raw(&b, ",\"footprint_pad\":");
      str(&b, p->footprint_pad);
      raw(&b, ",\"symbol_unit\":");
      if (p->has_symbol_unit)
        fmt(&b, "%u", p->symbol_unit);
      else
        raw(&b, "null");
      raw(&b, ",\"body_style\":");
      if (p->has_body_style)
        fmt(&b, "%u", p->body_style);
      else
        raw(&b, "null");
      raw(&b, ",\"part_electrical_spec\":");
      part_electrical_spec_json(&b, p);
      raw(&b, ",\"net\":");
      if (p->net_index == COPPER_TOPOLOGY_NO_NET)
        raw(&b, "null");
      else
        str(&b, t->nets[p->net_index].name);
      raw(&b, ",\"state\":");
      const char *state;
      if (p->net_index != COPPER_TOPOLOGY_NO_NET) {
        state = "connected";
      } else if (p->no_connect) {
        state = "no_connect";
      } else {
        state = "unassigned";
      }
      str(&b, state);
      raw(&b, "}");
    }
    raw(&b, "]}");
  }
  raw(&b, "],\"nets\":[");
  for (size_t i = 0; i < t->net_count; i++) {
    const CopperTopologyNet *n = &t->nets[i];
    if (i)
      raw(&b, ",");
    raw(&b, "{\"code\":");
    str(&b, n->code);
    raw(&b, ",\"name\":");
    str(&b, n->name);
    raw(&b, ",\"class\":");
    str(&b, n->net_class);

    raw(&b, ",\"purpose\":");
    str(&b, n->purpose);

    raw(&b, ",\"source\":");

    if (!n->has_source) {
      raw(&b, "null");
    } else {
      raw(&b, "{\"kind\":");
      str(&b, n->source_kind);

      raw(&b, ",\"reference\":");
      str(&b, n->source_reference);

      raw(&b, ",\"pin\":");
      str(&b, n->source_pin);

      raw(&b, ",\"description\":");
      str(&b, n->source_description);

      raw(&b, ",\"user_confirmed\":");
      raw(&b, n->source_user_confirmed ? "true" : "false");

      raw(&b, "}");
    }

    fmt(&b, ",\"connection_count\":%u}", n->connection_count);
  }
  raw(&b, "],\"issues\":[");
  for (size_t i = 0; i < t->issue_count; i++) {
    const CopperTopologyIssue *x = &t->issues[i];
    if (i)
      raw(&b, ",");
    raw(&b, "{\"code\":");
    str(&b, x->code);
    raw(&b, ",\"reference\":");
    str(&b, x->reference);
    raw(&b, ",\"pin\":");
    str(&b, x->pin);
    raw(&b, ",\"net\":");
    str(&b, x->net);
    raw(&b, ",\"message\":");
    str(&b, x->message);
    raw(&b, "}");
  }
  raw(&b, "]}");
  if (b.bad) {
    free(b.p);
    return NULL;
  }
  if (outlen)
    *outlen = b.n;
  return b.p;
}
FsStatus copper_topology_json_write_file(const CopperTopology *t,
                                         const char *path) {
  size_t n = 0;
  char *s = copper_topology_json_to_string(t, &n);
  if (!s)
    return FS_ERR_OUT_OF_MEMORY;
  FsStatus st = fs_write_file_atomic_replace(path, s, n);
  free(s);
  return st;
}
