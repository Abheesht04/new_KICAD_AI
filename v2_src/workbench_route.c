#include "workbench_route.h"
#include "workbench_stdio.h"
#include "copper_spice.h"
#include "filesystem.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MAX_VERTICES 4096u
#define MAX_EDGES 65536u
#define MAX_LABELS 65536u
#define NONE UINT32_MAX

typedef struct Edge {
  unsigned a, b;
  double resistance, reactance, ampacity;
  uint32_t next;
} Edge;
typedef struct Label {
  uint32_t vertex, parent, edge, next;
  double r, x;
  int dead, expanded;
} Label;
/* Forward directed graph, all costs nonnegative. A label dominates another
 * at the same vertex if it is no worse in both R and X. This preserves paths
 * that trade longer/wider conductors for lower loss or better return paths.
 * No arbitrary weighting of incompatible physical dimensions is needed. */
static int insert_label(Label *labels, size_t *count, uint32_t *heads,
                        unsigned v, double r, double x, uint32_t parent,
                        uint32_t e) {
  for (uint32_t j = heads[v]; j != NONE; j = labels[j].next) {
    if (!labels[j].dead && labels[j].r <= r && labels[j].x <= x)
      return 1;
  }
  if (*count == MAX_LABELS)
    return 0;
  for (uint32_t j = heads[v]; j != NONE; j = labels[j].next) {
    if (!labels[j].dead && r <= labels[j].r && x <= labels[j].x)
      labels[j].dead = 1;
  }
  uint32_t index = (uint32_t)(*count)++;
  labels[index] = (Label){v, parent, e, heads[v], r, x, 0, 0};
  heads[v] = index;
  return 1;
}
int wb_route_physics(const char *graph_path, const char *deck,
                     const char *branch) {
  Arena arena;
  arena_init(&arena, 65536);
  const unsigned char *bytes;
  size_t length, line = 0;
  CspNetlist n;
  CspAnalysisResult op;
  int rc = 2;
  FILE *f = NULL;
  Edge *edges = NULL;
  Label *labels = NULL;
  uint32_t *adj = NULL, *heads = NULL;
  if (fs_read_file_arena(&arena, deck, &bytes, &length) != FS_OK ||
      csp_parse(&arena, (const char *)bytes, &n, &line) != CSP_OK ||
      (n.analysis.kind != CSP_ANALYSIS_OP &&
       n.analysis.kind != CSP_ANALYSIS_NONE) ||
      csp_run_analysis(&arena, &n, &op) != CSP_OK ||
      op.kind != CSP_ANALYSIS_OP || !op.data.op.converged) {
    fprintf(stderr, "A converged .OP deck is required (parse line %zu).\n",
            line);
    goto done;
  }
  size_t branch_index = SIZE_MAX;
  for (size_t i = 0; i < n.element_count; i++)
    if (!strcmp(n.elements[i].name, branch))
      branch_index = i;
  if (branch_index == SIZE_MAX ||
      branch_index >= op.data.op.element_current_count) {
    fprintf(stderr, "Specified branch is absent from the OP result.\n");
    goto done;
  }
  double current = fabs(op.data.op.element_currents_a[branch_index]);
  if (!isfinite(current) || current <= 0) {
    fprintf(stderr,
            "Zero/nonfinite branch current: provide a meaningful load case.\n");
    goto done;
  }
  f = wb_fopen(graph_path, "rb");
  if (!f)
    goto done;
  unsigned vertices, source, target;
  double frequency, max_drop, max_x;
  char row[1024], extra;
  if (!fgets(row, sizeof(row), f) ||
      WB_SSCANF(row, "%u %u %u %lf %lf %lf %c", &vertices, &source, &target,
             &frequency, &max_drop, &max_x, &extra WB_SCAN_CHAR_BUFFER_SIZE(&extra)) != 6 ||
      vertices < 2 || vertices > MAX_VERTICES || source >= vertices ||
      target >= vertices || source == target || !isfinite(frequency) ||
      frequency < 0 || !isfinite(max_drop) || max_drop <= 0 ||
      !isfinite(max_x) || max_x < 0) {
    fprintf(stderr, "Invalid graph header.\n");
    goto done;
  }
  edges = calloc(MAX_EDGES, sizeof(*edges));
  labels = calloc(MAX_LABELS, sizeof(*labels));
  adj = malloc(vertices * sizeof(*adj));
  heads = malloc(vertices * sizeof(*heads));
  if (!edges || !labels || !adj || !heads)
    goto done;
  for (unsigned i = 0; i < vertices; i++)
    adj[i] = heads[i] = NONE;
  size_t ne = 0, nl = 0;
  while (fgets(row, sizeof(row), f)) {
    if (row[0] == '#' || row[0] == '\n')
      continue;
    unsigned a, b;
    double length_mm, width_mm, thickness_um, loop_nh, ampacity;
    if (WB_SSCANF(row, "%u %u %lf %lf %lf %lf %lf %c", &a, &b, &length_mm,
               &width_mm, &thickness_um, &loop_nh, &ampacity, &extra WB_SCAN_CHAR_BUFFER_SIZE(&extra)) != 7 ||
        a >= vertices || b >= vertices || a == b || ne == MAX_EDGES ||
        !isfinite(length_mm) || length_mm <= 0 || !isfinite(width_mm) ||
        width_mm <= 0 || !isfinite(thickness_um) || thickness_um <= 0 ||
        !isfinite(loop_nh) || loop_nh < 0 || !isfinite(ampacity) ||
        ampacity <= 0) {
      fprintf(stderr, "Invalid graph edge %zu.\n", ne + 1);
      goto done;
    }
    double r = 0.01724 * length_mm / (width_mm * thickness_um);
    double x = 6.283185307179586 * frequency * loop_nh * 1e-9;
    if (!isfinite(r) || !isfinite(x) || r <= 0)
      goto done;
    edges[ne] = (Edge){a, b, r, x, ampacity, adj[a]};
    adj[a] = (uint32_t)ne++;
  }
  if (ferror(f) || !ne)
    goto done;
  if (!insert_label(labels, &nl, heads, source, 0, 0, NONE, NONE))
    goto done;
  uint32_t solution = NONE;
  /* Label-setting search ordered by resistance. The first target label
   * extracted is the minimum-R feasible label. A finite capacity returns
   * UNVERIFIED, never a possibly suboptimal success. */
  for (;;) {
    uint32_t best = NONE;
    for (uint32_t i = 0; i < (uint32_t)nl; i++) {
      if (labels[i].dead || labels[i].expanded)
        continue;
      if (best == NONE || labels[i].r < labels[best].r ||
          (labels[i].r == labels[best].r && labels[i].x < labels[best].x))
        best = i;
    }
    if (best == NONE)
      break;
    Label *l = &labels[best];
    l->expanded = 1;
    if (l->vertex == target) {
      solution = best;
      break;
    }
    for (uint32_t ei = adj[l->vertex]; ei != NONE; ei = edges[ei].next) {
      const Edge *e = &edges[ei];
      double r = l->r + e->resistance, x = l->x + e->reactance;
      if (current > e->ampacity || current * r > max_drop || x > max_x ||
          !isfinite(r) || !isfinite(x))
        continue;
      if (!insert_label(labels, &nl, heads, e->b, r, x, best, ei)) {
        fprintf(stderr, "Label capacity exceeded; optimum UNVERIFIED.\n");
        goto done;
      }
    }
  }
  if (solution == NONE) {
    puts("No feasible path within the supplied graph and electrical limits.");
    rc = 1;
    goto done;
  }
  uint32_t *trace = malloc(nl * sizeof(*trace));
  if (!trace)
    goto done;
  size_t k = 0;
  for (uint32_t i = solution; i != NONE; i = labels[i].parent)
    trace[k++] = i;
  printf("MNA branch %s: %.9g A | path:", branch, current);
  while (k)
    printf(" %u", labels[trace[--k]].vertex);
  free(trace);
  Label *l = &labels[solution];
  printf("\nR %.9g ohm | drop %.9g V | copper loss %.9g W | loop X %.9g ohm | "
         "labels %zu\n",
         l->r, current * l->r, current * current * l->r, l->x, nl);
  puts("Minimum resistance within supplied graph/limits. Single branch "
       "fixed-current model; no full-board geometry, thermal or EM "
       "certification.");
  rc = 0;
done:
  if (f)
    fclose(f);
  free(edges);
  free(labels);
  free(adj);
  free(heads);
  arena_destroy(&arena);
  return rc;
}
