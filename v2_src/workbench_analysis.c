#include "workbench_analysis.h"
#include "workbench_stdio.h"
#include "copper_spice.h"
#include "filesystem.h"
#include "json_extractor.h"
#include "pcb_physics.h"
#include "r5_kicad_drc.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static size_t node(const CspNetlist *n, const char *s) {
  if (!strcmp(s, "0"))
    return 0;
  for (size_t i = 0; i < n->node_count; i++)
    if (!strcmp(n->node_names[i], s))
      return i + 1;
  return SIZE_MAX;
}
static void csv_name(FILE *f, const char *name) {
  fputc('"', f);
  for (; *name; name++) {
    if (*name == '"')
      fputc('"', f);
    fputc(*name, f);
  }
  fputc('"', f);
}
int wb_op(const char *deck, const char *csv) {
  Arena a;
  arena_init(&a, 65536);
  const unsigned char *b;
  size_t len, line = 0;
  CspNetlist n;
  CspAnalysisResult r;
  int rc = 2;
  if (fs_read_file_arena(&a, deck, &b, &len) != FS_OK ||
      csp_parse(&a, (const char *)b, &n, &line) != CSP_OK ||
      (n.analysis.kind != CSP_ANALYSIS_OP &&
       n.analysis.kind != CSP_ANALYSIS_NONE) ||
      csp_run_analysis(&a, &n, &r) != CSP_OK || r.kind != CSP_ANALYSIS_OP ||
      !r.data.op.converged) {
    fprintf(stderr, "Converged .OP deck required (parse line %zu).\n", line);
    goto done;
  }
  MnaOperatingPoint *op = &r.data.op;
  if (op->node_voltage_count != n.node_count + 1 ||
      op->element_current_count != n.element_count)
    goto done;
  for (size_t i = 0; i < op->node_voltage_count; i++)
    if (!isfinite(op->node_voltages_v[i]))
      goto done;
  for (size_t i = 0; i < op->element_current_count; i++)
    if (!isfinite(op->element_currents_a[i]))
      goto done;
  FILE *f = wb_fopen(csv, "wbx");
  if (!f)
    goto done;
  fputs("kind,name,value,unit\n", f);
  for (size_t i = 0; i < op->node_voltage_count; i++) {
    fputs("node,", f);
    csv_name(f, i ? n.node_names[i - 1] : "0");
    fprintf(f, ",%.17g,V\n", op->node_voltages_v[i]);
  }
  for (size_t i = 0; i < n.element_count; i++) {
    fputs("branch,", f);
    csv_name(f, n.elements[i].name);
    fprintf(f, ",%.17g,A\n", op->element_currents_a[i]);
  }
  int bad = ferror(f);
  if (fclose(f) != 0)
    bad = 1;
  if (bad)
    goto done;
  printf("DC OP: %zu nodes | %zu branch currents | converged | residual %.9g | "
         "iterations %u\n",
         op->node_voltage_count, n.element_count, op->scaled_residual,
         op->iterations);
  printf("Model evidence: %s (not a physical board extraction)\n", csv);
  rc = 0;
done:
  arena_destroy(&a);
  return rc;
}
int wb_ac(const char *deck, const char *ip, const char *in, const char *op,
          const char *on, const char *csv) {
  Arena a;
  arena_init(&a, 65536);
  const unsigned char *b;
  size_t len, line = 0;
  CspNetlist n;
  CspAnalysisResult r;
  int rc = 2;
  FILE *f = NULL;
  if (fs_read_file_arena(&a, deck, &b, &len) != FS_OK || !len)
    goto done;
  if (csp_parse(&a, (const char *)b, &n, &line) != CSP_OK ||
      n.analysis.kind != CSP_ANALYSIS_AC) {
    fprintf(stderr, "Explicit supported .AC deck required; parse line %zu.\n",
            line);
    goto done;
  }
  size_t p = node(&n, ip), q = node(&n, in), x = node(&n, op), y = node(&n, on);
  if (p == SIZE_MAX || q == SIZE_MAX || x == SIZE_MAX || y == SIZE_MAX ||
      p == q || x == y) {
    fprintf(stderr, "Unknown or identical differential port nodes.\n");
    goto done;
  }
  if (csp_run_analysis(&a, &n, &r) != CSP_OK || r.kind != CSP_ANALYSIS_AC) {
    fprintf(stderr, "AC solve failed.\n");
    goto done;
  }
  CspAcSweepResult *s = &r.data.ac;
  if (!s->points || s->node_voltage_count != n.node_count + 1)
    goto done;
  if (fs_file_exists(csv)) {
    fprintf(stderr, "CSV already exists.\n");
    goto done;
  }
  f = wb_fopen(csv, "wbx");
  if (!f)
    goto done;
  fputs("frequency_hz,input_real_v,input_imag_v,output_real_v,output_imag_v,"
        "gain_real,gain_imag,gain_db,phase_deg,phase_unwrapped_deg,status\n",
        f);
  double previous = 0, offset = 0, peak = -INFINITY, peak_f = 0;
  size_t valid = 0, zero = 0;
  int contiguous = 0;
  for (size_t i = 0; i < s->points; i++) {
    Cplx *v = s->node_voltages_v + i * s->node_voltage_count;
    Cplx vin = cplx_sub(v[p], v[q]), vout = cplx_sub(v[x], v[y]), h;
    double freq = s->frequency_hz[i];
    fprintf(f, "%.17g,%.17g,%.17g,%.17g,%.17g,", freq, vin.re, vin.im, vout.re,
            vout.im);
    if (!cplx_div(vout, vin, &h) || !cplx_isfinite(h) ||
        cplx_abs(vin) < 1e-15) {
      fputs(",,,,,UNDEFINED_INPUT\n", f);
      zero++;
      offset = 0;
      contiguous = 0;
      continue;
    }
    double mag = cplx_abs(h);
    if (!(mag > 0) || !isfinite(mag)) {
      fprintf(f, "%.17g,%.17g,,,,ZERO_OR_INVALID_GAIN\n", h.re, h.im);
      zero++;
      offset = 0;
      contiguous = 0;
      continue;
    }
    double db = 20 * log10(mag), ph = cplx_arg_deg(h);
    if (contiguous) {
      double delta = ph - previous;
      if (delta > 180)
        offset -= 360;
      else if (delta < -180)
        offset += 360;
    }
    previous = ph;
    contiguous = 1;
    fprintf(f, "%.17g,%.17g,%.17g,%.17g,%.17g,MODELED\n", h.re, h.im, db, ph,
            ph + offset);
    valid++;
    if (db > peak) {
      peak = db;
      peak_f = freq;
    }
  }
  int bad = ferror(f);
  if (fclose(f) != 0)
    bad = 1;
  f = NULL;
  if (bad)
    goto done;
  printf("AC: %zu/%zu defined samples | peak %.6g dB at %.6g Hz | max residual "
         "%.6g | max pivot growth %.6g\n",
         valid, s->points, peak, peak_f, s->maximum_relative_residual,
         s->maximum_pivot_growth_estimate);
  printf("Transfer CSV: %s (model only; not board SI)\n", csv);
  rc = zero || !valid ? 2 : 0;
done:
  if (f)
    fclose(f);
  arena_destroy(&a);
  return rc;
}
/* Strict findings parser: scope gaps and exceptions cannot be a clean gate. */
int wb_oracle_report(const char *kind, const char *path) {
  Arena a;
  arena_init(&a, 65536);
  const unsigned char *b;
  size_t len;
  int rc = 2;
  if (fs_read_file_arena(&a, path, &b, &len) != FS_OK)
    goto done;
  if (!strcmp(kind, "drc")) {
    R5KicadDrcReport r = {0};
    R5KicadDrcStatus st =
        r5_kicad_drc_parse(&a, (const char *)b, len, &r, NULL);
    printf("DRC: %zu errors, %zu warnings, %zu unconnected, %zu parity, %zu "
           "excluded, %zu ignored | %s\n",
           r.error_count, r.warning_count, r.unconnected_count,
           r.schematic_parity_count, r.excluded_count, r.ignored_check_count,
           r5_kicad_drc_status_name(st));
    if (r.error_count || r.warning_count || r.unconnected_count ||
        r.schematic_parity_count)
      rc = 1;
    else if (st == R5_KICAD_DRC_OK && r.scope_complete && !r.excluded_count &&
             !r.ignored_check_count)
      rc = 0;
    goto done;
  }
  if (strcmp(kind, "erc")) {
    goto done;
  }
  CopperJsonDocument d;
  if (copper_json_parse(&a, (const char *)b, len, &d, NULL) != COPPER_JSON_OK)
    goto done;
  size_t sheets = copper_json_object_get(&d, d.root, "sheets"), errs = 0,
         warns = 0, unknown = 0, excluded = 0;
  if (sheets == COPPER_JSON_NO_TOKEN ||
      d.tokens[sheets].type != COPPER_JSON_ARRAY ||
      !d.tokens[sheets].child_count)
    goto done;
  for (size_t s = d.tokens[sheets].first_child; s != COPPER_JSON_NO_TOKEN;
       s = d.tokens[s].next_sibling) {
    size_t v = copper_json_object_get(&d, s, "violations");
    if (v == COPPER_JSON_NO_TOKEN || d.tokens[v].type != COPPER_JSON_ARRAY)
      goto done;
    for (size_t i = d.tokens[v].first_child; i != COPPER_JSON_NO_TOKEN;
         i = d.tokens[i].next_sibling) {
      const char *sev = NULL;
      size_t t = copper_json_object_get(&d, i, "severity"),
             e = copper_json_object_get(&d, i, "excluded");
      bool ex = false;
      if (e != COPPER_JSON_NO_TOKEN && !copper_json_token_bool(&d, e, &ex)) {
        unknown++;
        continue;
      }
      if (ex) {
        excluded++;
        continue;
      }
      if (!copper_json_token_string(&d, t, &a, &sev))
        unknown++;
      else if (!strcmp(sev, "error"))
        errs++;
      else if (!strcmp(sev, "warning"))
        warns++;
      else
        unknown++;
    }
  }
  /* KiCad ERC reports do not always publish scope. Never infer scope from an
   * empty report. */
  size_t inc = copper_json_object_get(&d, d.root, "included_severities"),
         ign = copper_json_object_get(&d, d.root, "ignored_checks");
  const char *schema = NULL, *source = NULL, *version = NULL, *date = NULL;
  int metadata =
      copper_json_token_string(
          &d, copper_json_object_get(&d, d.root, "$schema"), &a, &schema) &&
      strstr(schema, "/erc.v1.json") &&
      copper_json_token_string(&d, copper_json_object_get(&d, d.root, "source"),
                               &a, &source) &&
      *source &&
      copper_json_token_string(
          &d, copper_json_object_get(&d, d.root, "kicad_version"), &a,
          &version) &&
      *version &&
      copper_json_token_string(&d, copper_json_object_get(&d, d.root, "date"),
                               &a, &date) &&
      *date;
  int has_error = 0, has_warning = 0, scope = 0;
  if (inc != COPPER_JSON_NO_TOKEN && d.tokens[inc].type == COPPER_JSON_ARRAY &&
      ign != COPPER_JSON_NO_TOKEN && d.tokens[ign].type == COPPER_JSON_ARRAY &&
      !d.tokens[ign].child_count) {
    for (size_t i = d.tokens[inc].first_child; i != COPPER_JSON_NO_TOKEN;
         i = d.tokens[i].next_sibling) {
      const char *s = NULL;
      if (!copper_json_token_string(&d, i, &a, &s)) {
        unknown++;
        continue;
      }
      if (!strcmp(s, "error"))
        has_error = 1;
      else if (!strcmp(s, "warning"))
        has_warning = 1;
      else if (strcmp(s, "exclusion"))
        unknown++;
    }
    scope = metadata && has_error && has_warning;
  }
  printf(
      "ERC: %zu errors, %zu warnings, %zu excluded, %zu unknown | scope %s\n",
      errs, warns, excluded, unknown, scope ? "declared" : "unverified");
  rc = errs || warns ? 1 : (!scope || excluded || unknown ? 2 : 0);
done:
  arena_destroy(&a);
  return rc;
}
/* Strict TSV: id length_mm width_mm thickness_um current_a return_loop_nh
 * frequency_hz max_drop_v max_current_density_a_mm2 max_loop_reactance_ohm. */
int wb_path_compare(const char *path) {
  FILE *f = wb_fopen(path, "rb");
  if (!f)
    return 2;
  char line[2048], best[128] = {0};
  double best_loss = INFINITY;
  size_t count = 0, feasible = 0;
  int rc = 2;
  while (fgets(line, sizeof(line), f)) {
    if (line[0] == '#' || line[0] == '\n')
      continue;
    char id[128], extra;
    double l, w, t, i, ind, hz, dmax, jmax, xmax;
#if defined(_MSC_VER)
    int n = sscanf_s(line, "%127s %lf %lf %lf %lf %lf %lf %lf %lf %lf %c",
                     id, (unsigned)sizeof(id), &l, &w, &t, &i, &ind, &hz,
                     &dmax, &jmax, &xmax, &extra WB_SCAN_CHAR_BUFFER_SIZE(&extra));
#else
    int n = sscanf(line, "%127s %lf %lf %lf %lf %lf %lf %lf %lf %lf %c", id,
                   &l, &w, &t, &i, &ind, &hz, &dmax, &jmax, &xmax, &extra WB_SCAN_CHAR_BUFFER_SIZE(&extra));
#endif
    if (n != 10 || !isfinite(l) || !isfinite(w) || !isfinite(t) ||
        !isfinite(i) || !isfinite(ind) || !isfinite(hz) || !isfinite(dmax) ||
        !isfinite(jmax) || !isfinite(xmax) || l <= 0 || w <= 0 || t <= 0 ||
        i <= 0 || ind < 0 || hz < 0 || dmax <= 0 || jmax <= 0 || xmax < 0) {
      fprintf(stderr, "Invalid path row %zu\n", count + 1);
      goto done;
    }
    double resistance = 0.01724 * l / (w * t), drop = i * resistance,
           loss = i * i * resistance, j = i / (w * t / 1000),
           reactance = 6.283185307179586 * hz * ind *
                       1e-9; /* rho=0.01724 ohm mm^2/m; t in um */
    int ok = isfinite(loss) && isfinite(j) && isfinite(reactance) &&
             drop <= dmax && j <= jmax && reactance <= xmax;
    printf("%s | R=%.8g ohm | drop=%.8g V | loss=%.8g W | J=%.8g A/mm2 | "
           "Xloop=%.8g ohm | %s\n",
           id, resistance, drop, loss, j, reactance,
           ok ? "FEASIBLE_MODEL" : "REJECTED");
    count++;
    if (ok) {
      feasible++;
      if (loss < best_loss) {
        best_loss = loss;
        memcpy(best, id, strlen(id) + 1);
      }
    }
  }
  if (ferror(f) || !count) {
    goto done;
  }
  printf("%zu/%zu feasible | lowest DC copper loss: %s | supplied current and "
         "loop L; no route legality or field verification\n",
         feasible, count, feasible ? best : "none");
  rc = feasible ? 0 : 1;
done:
  fclose(f);
  return rc;
}
