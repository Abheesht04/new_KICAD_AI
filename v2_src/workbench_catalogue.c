#include "workbench_catalogue.h"
#include "filesystem.h"
#include "kicad_assets.h"
#include "part_catalogue.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int suffix(const char *s, const char *x) {
  size_t n = strlen(s), m = strlen(x);
  return n > m && !strcmp(s + n - m, x);
}
static int path(char *p, const char *a, const char *b) {
  return fs_path_join(p, FS_PATH_MAX, a, b) == FS_OK;
}
static int append(IRNode *n, IRNode *c) {
  return n && c && ir_list_append(n, c) == IR_STATUS_OK;
}
static int field(Arena *a, IRNode *n, const char *k, const char *v) {
  IRNode *f = ir_node_list_named(a, k);
  return f && append(f, ir_node_string(a, v)) && append(n, f);
}
static IRNode *root(Arena *a) {
  IRNode *r = ir_node_list_named(a, "copper_parts"),
         *s = ir_node_list_named(a, "schema");
  return append(s, ir_node_atom_u64(a, 2)) && append(r, s) ? r : NULL;
}
static int emit(const char *p, IRNode *r, int replace) {
  char *s = NULL;
  size_t n = 0;
  if (ir_to_string(r, NULL, &s, &n, NULL) != IR_STATUS_OK)
    return 0;
  FsStatus st = replace ? fs_write_file_atomic_replace(p, s, n)
                        : fs_write_file_atomic_exclusive(p, s, n);
  ir_string_free(s);
  return st == FS_OK;
}
static void id_for(const char *name, char id[68]) {
  unsigned char d[32];
  char h[65];
  fs_sha256_bytes(name, strlen(name), d);
  fs_sha256_hex(d, h);
  (void)snprintf(id, 68, "k_%s", h);
}
static int safe_segment(const char *s) {
  return *s && strcmp(s, ".") && strcmp(s, "..") && !strchr(s, '/') &&
         !strchr(s, '\\') && !strchr(s, ':');
}
/* Inspect exact default package only. Matching pin numbers are evidence of CAD
 * compatibility, not an independently verified manufacturer pin map. */
static const char *match_default(Arena *a, const char *fr,
                                 const KicadSymbolLibrary *lib,
                                 const KicadSymbolAsset *sym, char hash[65],
                                 KicadSymbolPin **matched_pins,
                                 size_t *matched_count) {
  const char *f = sym->footprint_default;
  if (!f || !*f)
    return "missing-default";
  const char *sep = strchr(f, ':');
  if (!sep || sep == f || strchr(sep + 1, ':') || (size_t)(sep - f) > 240)
    return "invalid-default";
  char nick[256], dir[280], file[FS_PATH_MAX], p[FS_PATH_MAX], q[FS_PATH_MAX];
  memcpy(nick, f, (size_t)(sep - f));
  nick[sep - f] = 0;
  if (!safe_segment(nick) || !safe_segment(sep + 1) ||
      strlen(sep + 1) > sizeof(file) - 12)
    return "invalid-default";
  (void)snprintf(dir, sizeof(dir), "%s.pretty", nick);
  (void)snprintf(file, sizeof(file), "%s.kicad_mod", sep + 1);
  if (!path(p, fr, dir) || !path(q, p, file))
    return "invalid-default";
  const unsigned char *b;
  size_t n;
  KicadFootprintAsset fp;
  KicadSymbolPin *pins;
  size_t count;
  if (fs_read_file_arena(a, q, &b, &n) != FS_OK)
    return "missing-footprint";
  unsigned char d[32];
  fs_sha256_bytes(b, n, d);
  fs_sha256_hex(d, hash);
  if (kicad_footprint_parse(a, (const char *)b, n, &fp, NULL) != KICAD_ASSET_OK)
    return "footprint-parse-failed";
  if (kicad_symbol_effective_pins(a, lib, sym, &pins, &count, NULL) !=
          KICAD_ASSET_OK ||
      !count)
    return "pins-unresolved";
  for (size_t i = 0; i < count; i++)
    if (!kicad_footprint_has_pad(&fp, pins[i].number))
      return "pin-pad-mismatch";
  for (size_t i = 0; i < fp.pad_count; i++) {
    const char *num = fp.pads[i].number;
    if (!num || !*num || !strcmp(fp.pads[i].type, "np_thru_hole"))
      continue;
    int found = 0;
    for (size_t j = 0; j < count; j++)
      if (!strcmp(num, pins[j].number))
        found = 1;
    if (!found)
      return "extra-pad";
  }
  if (count > PART_CATALOGUE_MAX_PINS)
    return "pin-count-unsupported";
  for (size_t i = 0; i < count; i++) {
    if (!pins[i].number || !*pins[i].number)
      return "pin-number-empty";
    for (size_t j = 0; j < i; j++)
      if (!strcmp(pins[i].number, pins[j].number))
        return "ambiguous-symbol-pin";
  }
  *matched_pins = pins;
  *matched_count = count;
  return "number-match-unverified";
}
int wb_catalogue_scan(const char *sr, const char *fr, const char *out,
                      const char *only) {
  FsDirectoryListing sy = {0}, fo = {0};
  Arena result;
  arena_init(&result, 65536);
  IRNode *r = root(&result),
         *inventory = ir_node_list_named(&result, "copper_footprints");
  size_t imported = 0, matched = 0, failed = 0, footprints = 0;
  int rc = 1;
  char dest[FS_PATH_MAX], p[FS_PATH_MAX], q[FS_PATH_MAX], id[FS_PATH_MAX],
      sr_abs[FS_PATH_MAX], fr_abs[FS_PATH_MAX];
  if (fs_path_absolute(sr_abs, sizeof(sr_abs), sr) != FS_OK ||
      fs_path_absolute(fr_abs, sizeof(fr_abs), fr) != FS_OK) {
    goto done;
  }
  sr = sr_abs;
  fr = fr_abs;
  if (!r || !inventory || fs_create_directories(out) != FS_OK ||
      fs_list_directory(sr, &sy) != FS_OK ||
      fs_list_directory(fr, &fo) != FS_OK)
    goto done;
  for (size_t i = 0; i < fo.count; i++) {
    const char *d = fo.entries[i].name;
    if (!fo.entries[i].is_directory || !suffix(d, ".pretty") || !path(p, fr, d))
      continue;
    FsDirectoryListing files = {0};
    if (fs_list_directory(p, &files) != FS_OK) {
      failed++;
      continue;
    }
    for (size_t j = 0; j < files.count; j++) {
      const char *f = files.entries[j].name;
      if (!files.entries[j].is_regular_file || !suffix(f, ".kicad_mod") ||
          !path(q, p, f))
        continue;
      int len = snprintf(id, sizeof(id), "%.*s:%.*s", (int)(strlen(d) - 7), d,
                         (int)(strlen(f) - 10), f);
      char h[65];
      if (len < 0 || (size_t)len >= sizeof(id) ||
          fs_sha256_file_hex(q, h) != FS_OK) {
        failed++;
        continue;
      }
      IRNode *e = ir_node_list_named(&result, "footprint");
      if (!field(&result, e, "id", id) || !field(&result, e, "sha256", h) ||
          !field(&result, e, "source", q) || !append(inventory, e)) {
        fs_free_directory_listing(&files);
        goto done;
      }
      footprints++;
    }
    fs_free_directory_listing(&files);
  }
  for (size_t i = 0; i < sy.count; i++) {
    const char *f = sy.entries[i].name;
    if (!sy.entries[i].is_regular_file || !suffix(f, ".kicad_sym") ||
        !path(p, sr, f))
      continue;
    Arena libmem;
    arena_init(&libmem, 65536);
    const unsigned char *b;
    size_t n;
    KicadSymbolLibrary lib;
    char sh[65];
    if (fs_read_file_arena(&libmem, p, &b, &n) != FS_OK ||
        kicad_symbol_library_parse(&libmem, (const char *)b, n, &lib, NULL) !=
            KICAD_ASSET_OK) {
      fprintf(stderr, "Unparsed symbol library: %s\n", p);
      failed++;
      arena_destroy(&libmem);
      continue;
    }
    unsigned char d[32];
    fs_sha256_bytes(b, n, d);
    fs_sha256_hex(d, sh);
    for (size_t j = 0; j < lib.symbol_count; j++) {
      const KicadSymbolAsset *s = &lib.symbols[j];
      int len = snprintf(id, sizeof(id), "%.*s:%s", (int)(strlen(f) - 10), f,
                         s->name);
      if (len < 0 || (size_t)len >= sizeof(id)) {
        failed++;
        continue;
      }
      if (only && strcmp(only, id))
        continue;
      if (strchr(id, '/') || strchr(id, '\\') || strstr(id, "..") ||
          strchr(strchr(id, ':') + 1, ':')) {
        failed++;
        continue;
      }
      Arena tmp;
      arena_init(&tmp, 32768);
      char fh[65] = {0}, cid[68];
      KicadSymbolPin *matched_pins = NULL;
      size_t matched_count = 0;
      KicadSymbolAsset effective = *s;
      const char *policy = NULL;
      if (!s->footprint_default || !*s->footprint_default) {
        if (!strcmp(id, "Device:R") || !strcmp(id, "Device:R_Small"))
          policy = "Resistor_SMD:R_0603_1608Metric";
        if (!strcmp(id, "Device:C") || !strcmp(id, "Device:C_Small"))
          policy = "Capacitor_SMD:C_0603_1608Metric";
        if (policy)
          effective.footprint_default = policy;
      }
      const char *status = match_default(&tmp, fr, &lib, &effective, fh,
                                         &matched_pins, &matched_count);
      id_for(id, cid);
      IRNode *part = ir_node_list_named(&result, "part");
      int ok = field(&result, part, "id", cid) &&
               field(&result, part, "symbol", id) &&
               field(&result, part, "description", s->name) &&
               field(&result, part, "cad_source", p) &&
               field(&result, part, "symbol_sha256", sh) &&
               field(&result, part, "cad_mapping_status", status);
      if (s->reference_prefix && strlen(s->reference_prefix) == 1 &&
          strchr("RCLDQMUJS", s->reference_prefix[0]))
        ok = ok && field(&result, part, "kind", s->reference_prefix);
      if (s->datasheet && *s->datasheet && strcmp(s->datasheet, "~"))
        ok = ok && field(&result, part, "datasheet", s->datasheet);
      if (s->footprint_filter && *s->footprint_filter)
        ok =
            ok && field(&result, part, "footprint_filter", s->footprint_filter);
      if (s->footprint_default && *s->footprint_default)
        ok = ok && field(&result, part, "cad_default_footprint",
                         s->footprint_default);
      if (policy)
        ok = ok && field(&result, part, "cad_footprint_policy",
                         "generic-0603-preview-v1");
      if (!strcmp(status, "number-match-unverified")) {
        ok = ok &&
             field(&result, part, "footprint", effective.footprint_default) &&
             field(&result, part, "footprint_sha256", fh);
        IRNode *maps = ir_node_list_named(&result, "pins");
        for (size_t k = 0; k < matched_count && ok; k++) {
          IRNode *pin = ir_node_list_named(&result, "pin");
          const char *num = matched_pins[k].number;
          ok = append(pin, ir_node_string(&result, num)) &&
               append(pin, ir_node_string(&result, num)) &&
               append(pin, ir_node_string(&result, num)) && append(maps, pin);
        }
        ok = ok && append(part, maps);
        matched++;
      }
      /* Keep unresolved identities searchable. Number-to-number maps above are
       * CAD-only, not verified manufacturer mappings. */
      if (!ok || !append(r, part)) {
        arena_destroy(&tmp);
        arena_destroy(&libmem);
        goto done;
      }
      imported++;
      arena_destroy(&tmp);
    }
    arena_destroy(&libmem);
  }
  if (!imported) {
    fprintf(stderr, "No symbols matched; catalogue not written.\n");
    goto done;
  }
  /* Validate the exact serialized document with the existing native parser. */
  {
    char *text = NULL;
    size_t len = 0;
    Arena v;
    arena_init(&v, 65536);
    PartCatalogue cat;
    PartCatalogueError err = {0};
    if (ir_to_string(r, NULL, &text, &len, NULL) != IR_STATUS_OK ||
        part_catalogue_parse(&v, text, len, &cat, &err) != PART_CATALOGUE_OK) {
      fprintf(stderr, "Native catalogue validation failed: %s\n",
              err.message ? err.message : "serialization");
      ir_string_free(text);
      arena_destroy(&v);
      goto done;
    }
    ir_string_free(text);
    arena_destroy(&v);
  }
  if (!path(dest, out, "kicad.parts.sx") || fs_file_exists(dest) ||
      !path(dest, out, "footprints.sx") || fs_file_exists(dest) ||
      !path(dest, out, "roots.sx") || fs_file_exists(dest)) {
    fprintf(
        stderr,
        "Snapshot destination already contains output. Use a new directory.\n");
    goto done;
  }
  if (!path(dest, out, "kicad.parts.sx") || !emit(dest, r, 0)) {
    fprintf(stderr, "Catalogue already exists or write failed; use a new "
                    "snapshot directory.\n");
    goto done;
  }
  if (!path(dest, out, "footprints.sx") || !emit(dest, inventory, 0))
    goto done;
  IRNode *roots = ir_node_list_named(&result, "copper_cad_roots_v1");
  char failures[32];
  (void)snprintf(failures, sizeof(failures), "%zu", failed);
  if (!field(&result, roots, "symbols", sr) ||
      !field(&result, roots, "footprints", fr) ||
      !field(&result, roots, "import_failures", failures) ||
      !path(dest, out, "roots.sx") || !emit(dest, roots, 0))
    goto done;
  printf("CAD catalogue: %zu symbols | %zu exact default number matches "
         "(UNVERIFIED) | %zu footprint files | %zu import failures\n",
         imported, matched, footprints, failed);
  rc = failed ? 2 : 0;
done:
  fs_free_directory_listing(&sy);
  fs_free_directory_listing(&fo);
  arena_destroy(&result);
  return rc;
}
int wb_catalogue_override(const char *base, const char *replacement,
                          const char *id, const char *out) {
  Arena a;
  arena_init(&a, 65536);
  PartCatalogue b, c;
  int rc = 1;
  if (part_catalogue_parse_file(&a, base, &b, NULL) != PART_CATALOGUE_OK ||
      part_catalogue_parse_file(&a, replacement, &c, NULL) !=
          PART_CATALOGUE_OK ||
      c.part_count != 1 || strcmp(c.parts[0].id, id) ||
      !part_catalogue_find(&b, id)) {
    fprintf(stderr, "Override must contain exactly one valid record with an "
                    "existing matching ID.\n");
    goto done;
  }
  IRNode *r = root(&a);
  if (!r)
    goto done;
  for (size_t i = 0; i < b.part_count; i++) {
    const PartRecord *p =
        !strcmp(b.parts[i].id, id) ? &c.parts[0] : &b.parts[i];
    if (!append(r, ir_node_clone(&a, p->source_record, NULL)))
      goto done;
  }
  if (!emit(out, r, 0)) {
    fprintf(stderr,
            "Output exists or could not be written. Original retained.\n");
    goto done;
  }
  printf("Override %s written to %s (original retained).\n", id, out);
  rc = 0;
done:
  arena_destroy(&a);
  return rc;
}
static int contains(const char *s, const char *q) {
  if (!s)
    return 0;
  for (; *s; s++) {
    size_t i = 0;
    while (q[i] && s[i] &&
           tolower((unsigned char)q[i]) == tolower((unsigned char)s[i]))
      i++;
    if (!q[i])
      return 1;
  }
  return !*q;
}
int wb_catalogue_search(const char *p, const char *q, size_t limit) {
  Arena a;
  arena_init(&a, 65536);
  PartCatalogue c;
  if (!*q || part_catalogue_parse_file(&a, p, &c, NULL) != PART_CATALOGUE_OK) {
    arena_destroy(&a);
    return 1;
  }
  size_t n = 0;
  for (size_t i = 0; i < c.part_count; i++) {
    const PartRecord *r = &c.parts[i];
    if (contains(r->id, q) || contains(r->symbol_id, q) ||
        contains(r->description, q) || contains(r->mpn, q)) {
      if (n < limit)
        printf("%s | %s | %s | %s\n", r->id, r->symbol_id ? r->symbol_id : "-",
               r->footprint_id ? r->footprint_id : "UNRESOLVED",
               part_record_sources_verified(r) ? "source-verified"
                                               : "UNVERIFIED");
      n++;
    }
  }
  printf("%zu matches (%zu displayed)\n", n, n < limit ? n : limit);
  arena_destroy(&a);
  return 0;
}

int wb_catalogue_export_part(const char *base, const char *id,
                             const char *out) {
  Arena a;
  arena_init(&a, 65536);
  PartCatalogue c;
  int rc = 2;
  if (part_catalogue_parse_file(&a, base, &c, NULL) != PART_CATALOGUE_OK)
    goto done;
  const PartRecord *p = part_catalogue_find(&c, id);
  IRNode *r = root(&a);
  if (p && r && append(r, ir_node_clone(&a, p->source_record, NULL)) &&
      emit(out, r, 0)) {
    printf("Exported editable record: %s\n", out);
    rc = 0;
  }
done:
  arena_destroy(&a);
  return rc;
}
int wb_footprint_search(const char *path, const char *query, size_t limit) {
  Arena a;
  arena_init(&a, 65536);
  IRNode *r = ir_parse_file(&a, path, NULL);
  const IRNode *h = ir_list_head(r);
  size_t n = 0;
  if (!h || strcmp(h->text, "copper_footprints") || !*query) {
    arena_destroy(&a);
    return 2;
  }
  for (const IRNode *e = h->next; e; e = e->next) {
    const IRNode *id = ir_child_at(ir_list_find(e, "id"), 1);
    if (id && id->kind == IR_NODE_STRING && contains(id->text, query)) {
      if (n < limit)
        puts(id->text);
      n++;
    }
  }
  printf("%zu matches (%zu displayed)\n", n, n < limit ? n : limit);
  arena_destroy(&a);
  return 0;
}
