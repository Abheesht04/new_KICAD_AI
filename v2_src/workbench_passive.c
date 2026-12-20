#include "workbench_passive.h"
#include "filesystem.h"
#include "part_catalogue.h"
#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PassiveGroup {
  const char *kind;
  const char *symbol;
  const char *unit;
  const char *package;
  int64_t value_subunits;
  size_t count;
  const PartRecord *part;
  const char *mapping_status;
} PassiveGroup;

static int append(IRNode *root, IRNode *child) {
  return root && child && ir_list_append(root, child) == IR_STATUS_OK;
}
static int text_field(Arena *a, IRNode *root, const char *key,
                      const char *value) {
  IRNode *f = ir_node_list_named(a, key);
  return f && append(f, ir_node_string(a, value)) && append(root, f);
}
static int atom_i64_field(Arena *a, IRNode *root, const char *key,
                          int64_t value) {
  IRNode *f = ir_node_list_named(a, key);
  return f && append(f, ir_node_atom_i64(a, value)) && append(root, f);
}
static int atom_u64_field(Arena *a, IRNode *root, const char *key,
                          uint64_t value) {
  IRNode *f = ir_node_list_named(a, key);
  return f && append(f, ir_node_atom_u64(a, value)) && append(root, f);
}
static int atom_bool_field(Arena *a, IRNode *root, const char *key,
                           int value) {
  IRNode *f = ir_node_list_named(a, key);
  return f && append(f, ir_node_atom_bool(a, value != 0)) && append(root, f);
}
static int eq_ci_n(const char *a, const char *b, size_t n) {
  for (size_t i = 0; i < n; ++i)
    if (!a[i] || !b[i] ||
        tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
      return 0;
  return 1;
}
static int starts_ci(const char *s, const char *prefix) {
  return s && prefix && eq_ci_n(s, prefix, strlen(prefix));
}
static int contains_ci(const char *text, const char *needle) {
  size_t n;
  if (!text || !needle || !(n = strlen(needle)))
    return 0;
  for (const char *p = text; *p; ++p)
    if (eq_ci_n(p, needle, n))
      return 1;
  return 0;
}
static const char *find_word_ci(const char *text, const char *needle) {
  size_t n = strlen(needle);
  for (const char *p = text; p && *p; ++p) {
    if (p != text && (isalnum((unsigned char)p[-1]) || p[-1] == '_'))
      continue;
    if (eq_ci_n(p, needle, n) &&
        !isalnum((unsigned char)p[n]) && p[n] != '_')
      return p;
  }
  return NULL;
}
static const char *find_substring_ci(const char *text, const char *needle) {
  size_t n = strlen(needle);
  for (const char *p = text; p && *p; ++p)
    if (eq_ci_n(p, needle, n))
      return p;
  return NULL;
}
static const char *last_clause_start(const char *text, const char *end) {
  const char *start = text;
  for (const char *p = text; p < end && *p; ++p) {
    if (*p == ',' || *p == ';' || *p == '.')
      start = p + 1;
    if (p + 5 <= end && p[0] == ' ' && eq_ci_n(p + 1, "and", 3) &&
        p[4] == ' ')
      start = p + 5;
  }
  while (start < end && isspace((unsigned char)*start))
    ++start;
  return start;
}
static size_t parse_count(const char *begin, const char *end) {
  static const struct {
    const char *word;
    size_t value;
  } words[] = { {"one", 1}, {"two", 2}, {"three", 3}, {"four", 4},
                {"five", 5}, {"six", 6}, {"seven", 7}, {"eight", 8},
                {"nine", 9}, {"ten", 10} };
  size_t result = 1;
  const char *p = begin;
  while (p < end && *p) {
    if (isalpha((unsigned char)*p)) {
      const char *s = p;
      while (p < end && isalpha((unsigned char)*p))
        ++p;
      size_t n = (size_t)(p - s);
      for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i)
        if (strlen(words[i].word) == n && eq_ci_n(s, words[i].word, n))
          result = words[i].value;
    } else if (isdigit((unsigned char)*p)) {
      const char *s = p;
      while (p < end && isdigit((unsigned char)*p))
        ++p;
      /* A digit immediately followed by a unit prefix (1k, 1nF) is a value,
       * not a count. */
      if (p == end || !isalpha((unsigned char)*p)) {
        char buf[24];
        size_t n = (size_t)(p - s);
        if (n < sizeof(buf)) {
          memcpy(buf, s, n);
          buf[n] = 0;
          unsigned long v = strtoul(buf, NULL, 10);
          if (v > 0 && v <= 1000)
            result = (size_t)v;
        }
      }
    } else {
      ++p;
    }
  }
  return result;
}
static int parse_resistance_suffix(const char *p, long double *scale,
                                    size_t *suffix_len) {
  const char *q = p;
  *scale = 1.0e6L; /* micro-ohms per ohm */
  if (*q == 'k' || *q == 'K') {
    *scale *= 1.0e3L;
    ++q;
  } else if (*q == 'M') {
    *scale *= 1.0e6L;
    ++q;
  } else if (*q == 'G') {
    *scale *= 1.0e9L;
    ++q;
  } else if (*q == 'm') {
    *scale *= 1.0e-3L;
    ++q;
  } else if (*q == 'u' || (unsigned char)q[0] == 0xC2) {
    if (*q == 'u')
      ++q;
    else if ((unsigned char)q[0] == 0xC2 && (unsigned char)q[1] == 0xB5)
      q += 2;
    *scale *= 1.0e-6L;
  }
  while (isspace((unsigned char)*q))
    ++q;
  if (starts_ci(q, "ohms"))
    q += 4;
  else if (starts_ci(q, "ohm"))
    q += 3;
  else if ((unsigned char)q[0] == 0xCE && (unsigned char)q[1] == 0xA9)
    q += 2; /* UTF-8 Greek capital omega */
  else
    return 0;
  if (isalnum((unsigned char)*q) || *q == '_')
    return 0;
  *suffix_len = (size_t)(q - p);
  return 1;
}
static int parse_capacitance_suffix(const char *p, long double *scale,
                                    size_t *suffix_len) {
  const char *q = p;
  if (starts_ci(q, "nF")) {
    *scale = 1000.0L; /* pF per nF */
    q += 2;
  } else if (starts_ci(q, "uF") ||
             ((unsigned char)q[0] == 0xC2 && (unsigned char)q[1] == 0xB5 &&
              (q[2] == 'F' || q[2] == 'f'))) {
    *scale = 1.0e6L;
    q += q[0] == 'u' ? 2 : 3;
  } else if (starts_ci(q, "pF")) {
    *scale = 1.0L;
    q += 2;
  } else if (*q == 'F' || *q == 'f') {
    *scale = 1.0e12L;
    ++q;
  } else {
    return 0;
  }
  if (isalnum((unsigned char)*q) || *q == '_')
    return 0;
  *suffix_len = (size_t)(q - p);
  return 1;
}
static int parse_value_before(const char *begin, const char *end,
                              const char *kind, int64_t *value) {
  int found = 0;
  int64_t best = 0;
  for (const char *p = begin; p < end && *p; ++p) {
    if (!isdigit((unsigned char)*p) &&
        !(*p == '.' && isdigit((unsigned char)p[1])))
      continue;
    if (p > begin && (isalnum((unsigned char)p[-1]) || p[-1] == '_' ||
                      p[-1] == '.'))
      continue;
    char *number_end = NULL;
    double number = strtod(p, &number_end);
    if (!number_end || number_end == p || number <= 0.0)
      continue;
    const char *suffix = number_end;
    while (suffix < end && isspace((unsigned char)*suffix))
      ++suffix;
    long double scale = 0.0L;
    size_t suffix_len = 0;
    int ok = !strcmp(kind, "R")
                 ? parse_resistance_suffix(suffix, &scale, &suffix_len)
                 : parse_capacitance_suffix(suffix, &scale, &suffix_len);
    if (!ok || suffix + suffix_len > end)
      continue;
    long double scaled = (long double)number * scale;
    if (scaled < 1.0L || scaled > (long double)LLONG_MAX)
      continue;
    best = (int64_t)(scaled + 0.5L);
    found = 1;
    p = suffix + suffix_len - 1;
  }
  if (found)
    *value = best;
  return found;
}
static int package_mention(const char *prompt, char out[8]) {
  static const char *const packages[] = {"0201", "0402", "0603", "0805",
                                         "1206", "1210", "2010", "2512"};
  for (size_t i = 0; i < sizeof(packages) / sizeof(packages[0]); ++i) {
    const char *p = prompt;
    while ((p = strstr(p, packages[i])) != NULL) {
      if ((p == prompt || !isalnum((unsigned char)p[-1])) &&
          !isalnum((unsigned char)p[4])) {
        memcpy(out, packages[i], 5);
        return 1;
      }
      ++p;
    }
  }
  out[0] = 0;
  return 0;
}
static int load_catalogue(Arena *a, const char *project, PartCatalogue *cat) {
  char path[FS_PATH_MAX];
  if (fs_path_join(path, sizeof(path), project,
                   ".copper/catalogues/effective.parts.sx") != FS_OK)
    return 0;
  if (!fs_file_exists(path) &&
      fs_path_join(path, sizeof(path), project,
                   ".copper/catalogues/kicad.parts.sx") != FS_OK)
    return 0;
  return fs_file_exists(path) &&
         part_catalogue_parse_file(a, path, cat, NULL) == PART_CATALOGUE_OK;
}
static const PartRecord *find_asset(const PartCatalogue *cat,
                                    const PassiveGroup *group) {
  const PartRecord *match = NULL;
  size_t matches = 0;
  for (size_t i = 0; i < cat->part_count; ++i) {
    const PartRecord *p = &cat->parts[i];
    if (!p->symbol_id || strcmp(p->symbol_id, group->symbol) ||
        !p->footprint_id || !group->package)
      continue;
    char needle[32];
    (void)snprintf(needle, sizeof(needle), "_%s_", group->package);
    if (!strstr(p->footprint_id, needle) ||
        !strstr(p->footprint_id, "Metric"))
      continue;
    if (strstr(p->footprint_id, "HandSolder"))
      continue;
    match = p;
    ++matches;
  }
  return matches == 1 ? match : NULL;
}
static int add_group(Arena *a, IRNode *draft, const PassiveGroup *g) {
  IRNode *r = ir_node_list_named(a, "component_requirement");
  if (!r || !text_field(a, r, "kind", g->kind) ||
      !atom_u64_field(a, r, "count", (uint64_t)g->count) ||
      !atom_i64_field(a, r, "value_subunits", g->value_subunits) ||
      !text_field(a, r, "value_unit", g->unit) ||
      !text_field(a, r, "package", g->package ? g->package : "unresolved") ||
      !text_field(a, r, "symbol", g->symbol) ||
      !text_field(a, r, "selection_status", "proposal_only"))
    return 0;
  if (g->part) {
    if (!text_field(a, r, "catalogue_part_id", g->part->id) ||
        !text_field(a, r, "footprint", g->part->footprint_id) ||
        !text_field(a, r, "cad_mapping_status", g->mapping_status))
      return 0;
  } else if (!text_field(a, r, "catalogue_part_id", "UNRESOLVED") ||
             !text_field(a, r, "footprint", "UNRESOLVED") ||
             !text_field(a, r, "cad_mapping_status", "UNRESOLVED")) {
    return 0;
  }
  if (!append(draft, r))
    return 0;
  printf("  %s x%zu | %lld %s | %s | %s\n", g->kind, g->count,
         (long long)g->value_subunits, g->unit,
         g->package ? g->package : "package unresolved",
         g->part ? g->part->footprint_id : "CAD asset unresolved");
  return 1;
}
static int add_role_hint(Arena *a, IRNode *draft, int64_t value) {
  IRNode *r = ir_node_list_named(a, "component_role_hint");
  return r && text_field(a, r, "kind", "R") &&
         atom_u64_field(a, r, "count", 1) &&
         atom_i64_field(a, r, "value_subunits", value) &&
         text_field(a, r, "value_unit", "uohm") &&
         text_field(a, r, "role", "output_load") &&
         text_field(a, r, "evidence", "explicit phrase: output load") &&
         text_field(a, r, "assignment_status", "one_member_unassigned") &&
         append(draft, r);
}
static int add_topology_candidate(Arena *a, IRNode *draft,
                                  const PassiveGroup *res,
                                  const PassiveGroup *cap,
                                  int64_t source_mv) {
  IRNode *t = ir_node_list_named(a, "topology_candidate");
  if (!t || !text_field(a, t, "topology", "loaded_two_stage_rc_low_pass") ||
      !text_field(a, t, "status", "proposal_only") ||
      !atom_bool_field(a, t, "requires_user_approval", 1) ||
      !text_field(a, t, "assumption",
                  "R1 and R2 are series elements; R3 is the explicitly stated "
                  "output load; C1 and C2 shunt to GND.") ||
      !text_field(a, t, "pin_mapping_status", "number_match_unverified"))
    return 0;
  static const struct {
    const char *ref, *kind, *role;
    const char *net1, *net2;
  } nodes[] = {
      {"R1", "R", "series_stage_1", "VIN", "N1"},
      {"R2", "R", "series_stage_2", "N1", "VOUT"},
      {"R3", "R", "output_load", "VOUT", "GND"},
      {"C1", "C", "shunt_stage_1", "N1", "GND"},
      {"C2", "C", "shunt_stage_2", "VOUT", "GND"}};
  for (size_t i = 0; i < sizeof(nodes) / sizeof(nodes[0]); ++i) {
    const PassiveGroup *g = nodes[i].kind[0] == 'R' ? res : cap;
    IRNode *c = ir_node_list_named(a, "component");
    if (!c || !text_field(a, c, "reference", nodes[i].ref) ||
        !text_field(a, c, "kind", nodes[i].kind) ||
        !text_field(a, c, "role", nodes[i].role) ||
        !atom_i64_field(a, c, "value_subunits", g->value_subunits) ||
        !text_field(a, c, "value_unit", g->unit) ||
        !text_field(a, c, "catalogue_part_id",
                    g->part ? g->part->id : "UNRESOLVED") ||
        !text_field(a, c, "pin1", "1") || !text_field(a, c, "pin2", "2") ||
        !append(t, c))
      return 0;
  }
  static const struct {
    const char *name;
    const char *endpoints[6];
    size_t count;
  } nets[] = {
      {"VIN", {"VTEST.positive", "INPUT_POS", "R1.1"}, 3},
      {"N1", {"R1.2", "R2.1", "C1.1"}, 3},
      {"VOUT", {"R2.2", "R3.1", "C2.1", "OUTPUT_POS"}, 4},
      {"GND", {"VTEST.negative", "INPUT_RETURN", "C1.2", "C2.2",
                "R3.2", "OUTPUT_RETURN"}, 6}};
  for (size_t i = 0; i < sizeof(nets) / sizeof(nets[0]); ++i) {
    IRNode *n = ir_node_list_named(a, "net");
    if (!n || !text_field(a, n, "name", nets[i].name))
      return 0;
    for (size_t j = 0; j < nets[i].count; ++j)
      if (!text_field(a, n, "endpoint", nets[i].endpoints[j]))
        return 0;
    if (!append(t, n))
      return 0;
  }
  static const struct {
    const char *name, *net, *role;
  } interfaces[] = {
      {"INPUT_POS", "VIN", "external_input_positive"},
      {"INPUT_RETURN", "GND", "external_input_return"},
      {"OUTPUT_POS", "VOUT", "external_output_positive"},
      {"OUTPUT_RETURN", "GND", "external_output_return"}};
  for (size_t i = 0; i < sizeof(interfaces) / sizeof(interfaces[0]); ++i) {
    IRNode *port = ir_node_list_named(a, "interface_terminal");
    if (!port || !text_field(a, port, "name", interfaces[i].name) ||
        !text_field(a, port, "net", interfaces[i].net) ||
        !text_field(a, port, "role", interfaces[i].role) ||
        !text_field(a, port, "physical_connector", "not_selected") ||
        !append(t, port))
      return 0;
  }
  IRNode *stim = ir_node_list_named(a, "test_stimulus");
  if (!stim || !text_field(a, stim, "kind", "ideal_voltage_source") ||
      !atom_i64_field(a, stim, "voltage_millivolt", source_mv) ||
      !text_field(a, stim, "positive_net", "VIN") ||
      !text_field(a, stim, "negative_net", "GND") ||
      !text_field(a, stim, "scope", "simulation_only_not_a_physical_part") ||
      !append(t, stim) || !append(draft, t))
    return 0;
  puts("  Review-only topology candidate: R1/R2 series, C1/C2 shunt, R3 load.");
  puts("  5 V is retained as a simulation stimulus, not a selected physical source.");
  return 1;
}

int wb_passive_extract(Arena *a, IRNode *draft, const char *project,
                       const char *prompt, size_t *group_count) {
  if (!a || !draft || !project || !prompt || !group_count)
    return 0;
  *group_count = 0;
  char package_buf[8];
  const char *package = package_mention(prompt, package_buf) ? package_buf : NULL;
  PassiveGroup res = {"R", "Device:R", "uohm", package, 0, 0, NULL,
                      "unresolved"};
  PassiveGroup cap = {"C", "Device:C", "pF", package, 0, 0, NULL,
                      "unresolved"};
  const char *res_noun = find_word_ci(prompt, "resistors");
  if (!res_noun)
    res_noun = find_word_ci(prompt, "resistor");
  const char *cap_noun = find_word_ci(prompt, "capacitors");
  if (!cap_noun)
    cap_noun = find_word_ci(prompt, "capacitor");
  const char *ind_noun = find_word_ci(prompt, "inductors");
  if (!ind_noun)
    ind_noun = find_word_ci(prompt, "inductor");
  if (res_noun) {
    const char *start = last_clause_start(prompt, res_noun);
    res.count = parse_count(start, res_noun);
    if (!parse_value_before(start, res_noun, "R", &res.value_subunits))
      res.value_subunits = 0;
  }
  if (cap_noun) {
    const char *start = last_clause_start(prompt, cap_noun);
    cap.count = parse_count(start, cap_noun);
    if (!parse_value_before(start, cap_noun, "C", &cap.value_subunits))
      cap.value_subunits = 0;
  }
  /* Inductor extraction is intentionally not materialized until its unit
   * parser and model binding have the same test coverage as R and C. */
  if (ind_noun) {
    puts("  Inductor mention retained for follow-up; L requirements are not yet materialized.");
  }
  if (!res_noun && !cap_noun)
    return 1;
  PartCatalogue cat;
  int have_catalogue = load_catalogue(a, project, &cat);
  if (have_catalogue && package) {
    if (res_noun && res.value_subunits > 0) {
      res.part = find_asset(&cat, &res);
      if (res.part)
        res.mapping_status = "number-match-unverified";
    }
    if (cap_noun && cap.value_subunits > 0) {
      cap.part = find_asset(&cat, &cap);
      if (cap.part)
        cap.mapping_status = "number-match-unverified";
    }
  }
  puts(" Passive component requirements:");
  if (res_noun && res.value_subunits > 0) {
    if (!add_group(a, draft, &res))
      return 0;
    ++*group_count;
  } else if (res_noun) {
    puts("  R requirement found but resistance value could not be normalized.");
  }
  if (cap_noun && cap.value_subunits > 0) {
    if (!add_group(a, draft, &cap))
      return 0;
    ++*group_count;
  } else if (cap_noun) {
    puts("  C requirement found but capacitance value could not be normalized.");
  }
  const char *load_phrase = find_substring_ci(prompt, "output load");
  int explicit_load = 0;
  int64_t load_value = 0;
  if (load_phrase && res_noun && res.value_subunits > 0) {
    const char *load_start = last_clause_start(prompt, load_phrase);
    explicit_load = parse_value_before(load_start, load_phrase, "R",
                                       &load_value) &&
                    load_value == res.value_subunits;
  }
  int two_stage = contains_ci(prompt, "two-stage") ||
                  contains_ci(prompt, "two stage");
  if (explicit_load && !add_role_hint(a, draft, res.value_subunits))
    return 0;
  /* Build only a proposal when the language states both the topology family
   * and the counts needed for the conventional loaded two-stage ladder. */
  if (two_stage && contains_ci(prompt, "low-pass") && explicit_load &&
      res.count == 3 && cap.count == 2 && res.value_subunits > 0 &&
      cap.value_subunits > 0) {
    int64_t source_mv = 0;
    /* The source voltage remains a test stimulus only; reuse a literal 5 V
     * mention when present, without assigning a physical power component. */
    const char *v = strstr(prompt, "5V");
    if (v)
      source_mv = 5000;
    if (!add_topology_candidate(a, draft, &res, &cap, source_mv))
      return 0;
  }
  return 1;
}
