#include "workbench_intake.h"
#include "workbench_passive.h"
#include "IR.h"
#include "filesystem.h"
#include "part_catalogue.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int append(IRNode *root, IRNode *child) {
  return root && child && ir_list_append(root, child) == IR_STATUS_OK;
}
static int text_field(Arena *a, IRNode *root, const char *key,
                      const char *text) {
  IRNode *f = ir_node_list_named(a, key);
  return append(f, ir_node_string(a, text)) && append(root, f);
}
static int int_field(Arena *a, IRNode *root, const char *key, uint64_t value) {
  IRNode *f = ir_node_list_named(a, key);
  return append(f, ir_node_atom_u64(a, value)) && append(root, f);
}
static int has_ci(const char *text, const char *term) {
  if (!text || !term || !*term)
    return 0;
  size_t n = strlen(term);
  for (size_t i = 0; text[i]; ++i) {
    size_t k = 0;
    while (k < n && text[i + k] &&
           tolower((unsigned char)text[i + k]) ==
               tolower((unsigned char)term[k]))
      ++k;
    if (k == n)
      return 1;
  }
  return 0;
}
static int word(const char *text, const char *term) {
  size_t n = strlen(term);
  for (size_t i = 0; text[i]; ++i) {
    if (i && isalnum((unsigned char)text[i - 1]))
      continue;
    size_t k = 0;
    while (k < n && text[i + k] &&
           tolower((unsigned char)text[i + k]) ==
               tolower((unsigned char)term[k]))
      ++k;
    if (k == n && !isalnum((unsigned char)text[i + k]))
      return 1;
  }
  return 0;
}
static int question(Arena *a, IRNode *r, const char *id, const char *why) {
  IRNode *q = ir_node_list_named(a, "unresolved");
  return text_field(a, q, "id", id) && text_field(a, q, "question", why) &&
         append(r, q);
}
/* SI mention extractor. Unit case matters for mA vs MA, etc. Unknown units are
 * ignored, not silently interpreted. All values retain their byte spans. */
typedef struct Unit {
  const char *spelling, *si, *quantity;
  double scale;
} Unit;
static const Unit units[] = {{"mV", "V", "voltage", 1e-3},
                             {"V", "V", "voltage", 1},
                             {"uA", "A", "current", 1e-6},
                             {"mA", "A", "current", 1e-3},
                             {"A", "A", "current", 1},
                             {"MHz", "Hz", "frequency", 1e6},
                             {"kHz", "Hz", "frequency", 1e3},
                             {"Hz", "Hz", "frequency", 1},
                             {"mm", "m", "length", 1e-3},
                             {"cm", "m", "length", 1e-2},
                             {"uF", "F", "capacitance", 1e-6},
                             {"nF", "F", "capacitance", 1e-9},
                             {"pF", "F", "capacitance", 1e-12},
                             {"k ohm", "ohm", "resistance", 1e3},
                             {"kohm", "ohm", "resistance", 1e3},
                             {"kΩ", "ohm", "resistance", 1e3},
                             {"M ohm", "ohm", "resistance", 1e6},
                             {"Mohm", "ohm", "resistance", 1e6},
                             {"ohms", "ohm", "resistance", 1},
                             {"ohm", "ohm", "resistance", 1},
                             {"mW", "W", "power", 1e-3},
                             {"W", "W", "power", 1}};
static int mentions(Arena *a, IRNode *r, const char *text, size_t *count) {
  for (size_t i = 0; text[i]; ++i) {
    if (!isdigit((unsigned char)text[i]) &&
        !(text[i] == '.' && isdigit((unsigned char)text[i + 1])))
      continue;
    if (i && (isalnum((unsigned char)text[i - 1]) || text[i - 1] == '.' ||
              text[i - 1] == '_' || text[i - 1] == '-'))
      continue;
    char *end;
    double v = strtod(text + i, &end);
    if (end == text + i || !isfinite(v))
      continue;
    const char *u = end;
    while (*u == ' ' || *u == '\t')
      ++u;
    for (size_t j = 0; j < sizeof(units) / sizeof(units[0]); ++j) {
      size_t len = strlen(units[j].spelling);
      if (strncmp(u, units[j].spelling, len) || isalnum((unsigned char)u[len]))
        continue;
      double si = v * units[j].scale;
      if (!isfinite(si))
        break;
      IRNode *m = ir_node_list_named(a, "quantity_mention");
      IRNode *value = ir_node_list_named(a, "si_value");
      if (!text_field(a, m, "quantity", units[j].quantity) ||
          !text_field(a, m, "unit", units[j].si) ||
          !append(value, ir_node_atom_double(a, si)) || !append(m, value) ||
          !int_field(a, m, "begin_byte", i) ||
          !int_field(a, m, "end_byte", (size_t)(u + len - text)) ||
          !text_field(a, m, "role", "unresolved") || !append(r, m))
        return 0;
      printf("  %-13s %.9g %s (role unresolved)\n", units[j].quantity, si,
             units[j].si);
      (*count)++;
      i = (size_t)(u + len - text) - 1;
      break;
    }
  }
  return 1;
}
static int candidates(Arena *a, IRNode *root, const char *project,
                      const char *query, size_t *count) {
  char path[FS_PATH_MAX];
  if (fs_path_join(path, sizeof(path), project,
                   ".copper/catalogues/effective.parts.sx") != FS_OK)
    return 0;
  if (!fs_file_exists(path) &&
      fs_path_join(path, sizeof(path), project,
                   ".copper/catalogues/kicad.parts.sx") != FS_OK)
    return 0;
  PartCatalogue cat;
  if (part_catalogue_parse_file(a, path, &cat, NULL) != PART_CATALOGUE_OK) {
    puts("  No readable catalogue. Run copper initialize first.");
    return 1;
  }
  for (size_t i = 0; i < cat.part_count; i++) {
    const PartRecord *p = &cat.parts[i];
    if (!has_ci(p->symbol_id, query) && !has_ci(p->mpn, query))
      continue;
    ++*count;
    if (*count > 24)
      continue;
    IRNode *candidate = ir_node_list_named(a, "cad_candidate");
    if (!text_field(a, candidate, "part_id", p->id) ||
        !text_field(a, candidate, "symbol",
                    p->symbol_id ? p->symbol_id : "UNRESOLVED") ||
        !text_field(a, candidate, "footprint",
                    p->footprint_id ? p->footprint_id : "UNRESOLVED") ||
        !text_field(a, candidate, "status", "proposal-only") ||
        !append(root, candidate))
      return 0;
    printf("  %s | %s | %s\n", p->symbol_id ? p->symbol_id : "-",
           p->footprint_id ? p->footprint_id : "UNRESOLVED", p->id);
  }
  return 1;
}
int wb_intake(const char *project, const char *prompt) {
  if (!project || !fs_directory_exists(project) || !prompt || !*prompt ||
      strlen(prompt) > 32768)
    return 64;
  Arena a;
  arena_init(&a, 65536);
  int rc = 2;
  size_t count = 0, found = 0;
  IRNode *r = ir_node_list_named(&a, "copper_requirement_draft_v1");
  if (!r || !text_field(&a, r, "raw_prompt", prompt) ||
      !text_field(&a, r, "status", "needs_review"))
    goto done;
  /* Multiple contradictory family mentions are retained as separate proposals.
   */
  const char *family[3] = {"STM32", "ESP32", "ATmega328"};
  int seen[3] = {has_ci(prompt, "stm32") || word(prompt, "stm"),
                 has_ci(prompt, "esp32") || word(prompt, "esp"),
                 word(prompt, "arduino") || has_ci(prompt, "atmega328")};
  const char *interfaces[] = {"USB", "UART",     "I2C",   "SPI",
                              "SWD", "JTAG",     "Wi-Fi", "Bluetooth",
                              "CAN", "Ethernet", "GPIO"};
  puts("\n COPPER / REQUIREMENT REVIEW\n ----------------------------\n "
       "Explicit quantity mentions:");
  if (!mentions(&a, r, prompt, &count)) {
    goto done;
  }
  if (!count)
    puts("  none recognized");
  size_t passive_groups = 0;
  if (!wb_passive_extract(&a, r, project, prompt, &passive_groups))
    goto done;
  if (passive_groups)
    printf("  %zu passive component group(s) extracted; values remain instance "
           "requirements and CAD choices remain proposals.\n",
           passive_groups);
  puts(" Family / catalogue proposals:");
  int families = 0;
  for (size_t i = 0; i < 3; i++)
    if (seen[i]) {
      families++;
      printf("  Family: %s (not an exact MPN)\n", family[i]);
      if (!text_field(&a, r, "family_mention", family[i]))
        goto done;
      size_t n = 0;
      if (!candidates(&a, r, project, family[i], &n))
        goto done;
      found += n;
      printf("  %zu local family matches; first 24 shown.\n", n);
    }
  if (!families)
    puts("  No recognized MCU family; generic requirement draft retained.");
  for (size_t i = 0; i < sizeof(interfaces) / sizeof(interfaces[0]); i++)
    if (word(prompt, interfaces[i]))
      if (!text_field(&a, r, "interface_mention", interfaces[i]))
        goto done;
  if (families &&
      (!question(&a, r, "controller",
                 "Select exact MCU/module/package, reviewed datasheet and "
                 "supported pin map.") ||
       !question(&a, r, "programming",
                 "Specify programming/debug method, boot straps, reset and "
                 "clock requirements.") ||
       !question(&a, r, "support",
                 "Resolve decoupling, power sequencing, required pull "
                 "resistors and interface protection from exact part data.")))
    goto done;
  if (!question(&a, r, "power",
                "Confirm source, rail roles, maximum load/current and "
                "allowable voltage drops.") ||
      !question(&a, r, "mechanical",
                "Confirm dimensions, connectors and placement constraints.") ||
      !question(&a, r, "manufacturing",
                "Select exact fabrication/assembly profile and verified "
                "orderable parts.") ||
      !question(&a, r, "topology",
                "Approve a complete typed R3 component/net/NC proposal before "
                "compilation."))
    goto done;
  char dir[FS_PATH_MAX], path[FS_PATH_MAX], name[64], *text = NULL;
  size_t size = 0;
  if (fs_path_join(dir, sizeof(dir), project, ".copper/workbench/requests") !=
          FS_OK ||
      fs_create_directories(dir) != FS_OK ||
      ir_to_string(r, NULL, &text, &size, NULL) != IR_STATUS_OK)
    goto done;
  int ok = 0;
  for (unsigned i = 1; i < 100000; i++) {
    (void)snprintf(name, sizeof(name), "request-%05u.sx", i);
    if (fs_path_join(path, sizeof(path), dir, name) != FS_OK)
      break;
    FsStatus s = fs_write_file_atomic_exclusive(path, text, size);
    if (s == FS_OK) {
      ok = 1;
      break;
    }
    if (s != FS_ERR_ALREADY_EXISTS)
      break;
  }
  ir_string_free(text);
  if (!ok)
    goto done;
  printf("\n Draft: %s\n %zu numeric mentions, %zu local family candidates\n "
         "BLOCKED: exact component selection, electrical roles and canonical "
         "topology require review.\n",
         path, count, found);
  rc = 0;
done:
  arena_destroy(&a);
  return rc;
}
