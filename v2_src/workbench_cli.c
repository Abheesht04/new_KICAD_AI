#include "workbench_cli.h"
#include "connectivity.h"
#include "copper_cli_workflows.h"
#include "copper_project.h"
#include "copper_r3.h"
#include "design_state.h"
#include "dfm_check.h"
#include "kicad_asset_resolver.h"
#include "pcb_physics.h"
#include "sha256.h"
#include "workbench_analysis.h"
#include "workbench_cam.h"
#include "workbench_catalogue.h"
#include "workbench_intake.h"
#include "workbench_route.h"
#include "workbench_stdio.h"
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif
#define STAGES 10
static const char *const names[STAGES] = {
    "intent", "compile", "erc", "connectivity", "drc",
    "dfm",    "physics", "dc",  "ac",           "cam"};
static const char *const keys[] = {
    "intent",       "config",         "schematic", "board",      "rules",
    "deck",         "input-pos",      "input-neg", "output-pos", "output-neg",
    "thickness-nm", "temperature-mc", "kicad-cli", "compile",    "op-deck"};
#define NK (sizeof(keys) / sizeof(keys[0]))
typedef struct {
  const char *v[NK];
} Plan;
typedef struct {
  char project[FS_PATH_MAX], root[FS_PATH_MAX], plan[FS_PATH_MAX],
      run[FS_PATH_MAX], lock[FS_PATH_MAX], stop[FS_PATH_MAX],
      state[FS_PATH_MAX];
} Workspace;
typedef struct {
  int next, code[STAGES];
  char fingerprint[65];
} State;
static volatile sig_atomic_t interrupted;
static void on_interrupt(int sig) {
  (void)sig;
  interrupted = 1;
}
static int join(char *p, const char *a, const char *b) {
  return fs_path_join(p, FS_PATH_MAX, a, b) == FS_OK;
}
static int setup(Workspace *w, const char *project) {
  char abs[FS_PATH_MAX], c[FS_PATH_MAX];
  return fs_path_absolute(abs, sizeof(abs), project) == FS_OK &&
         fs_directory_exists(abs) &&
         (memcpy(w->project, abs, strlen(abs) + 1) != NULL) &&
         join(c, abs, ".copper") && join(w->root, c, "workbench") &&
         fs_create_directories(w->root) == FS_OK &&
         join(w->plan, w->root, "plan.sx") && join(w->run, w->root, "run") &&
         join(w->lock, w->root, "lock") && join(w->stop, w->root, "stop") &&
         join(w->state, w->run, "state.txt");
}
static int lock(Workspace *w) {
  if (fs_create_directory(w->lock) != FS_OK) {
    fprintf(stderr, "Workspace locked. Stop requests are allowed; do not "
                    "remove lock while a process is running.\n");
    return 0;
  }
  return 1;
}
static void unlock(Workspace *w) {
  if (fs_remove_tree(w->lock) != FS_OK)
    fprintf(stderr, "WARNING: could not clear workbench lock.\n");
}
static int idx(const char *s) {
  for (size_t i = 0; i < NK; i++)
    if (!strcmp(keys[i], s))
      return (int)i;
  return -1;
}
static int is_path(int i) { return i <= 5 || i == 12 || i == 14; }
static const char *get(const Plan *p, const char *key) {
  return p->v[idx(key)];
}
static int save_plan(const Workspace *w, const Plan *p, int replace) {
  Arena a;
  arena_init(&a, 4096);
  IRNode *r = ir_node_list_named(&a, "copper_workbench_v1");
  int ok = r != NULL;
  for (size_t i = 0; ok && i < NK; i++)
    if (p->v[i]) {
      IRNode *f = ir_node_list_named(&a, keys[i]);
      ok = f &&
           ir_list_append(f, ir_node_string(&a, p->v[i])) == IR_STATUS_OK &&
           ir_list_append(r, f) == IR_STATUS_OK;
    }
  char *s = NULL;
  size_t n = 0;
  if (ok)
    ok = ir_to_string(r, NULL, &s, &n, NULL) == IR_STATUS_OK;
  if (ok)
    ok = (replace ? fs_write_file_atomic_replace(w->plan, s, n)
                  : fs_write_file_atomic_exclusive(w->plan, s, n)) == FS_OK;
  ir_string_free(s);
  arena_destroy(&a);
  return ok;
}
static int read_plan(const Workspace *w, Arena *a, Plan *p) {
  IRNode *r = ir_parse_file(a, w->plan, NULL);
  const IRNode *h = ir_list_head(r);
  memset(p, 0, sizeof(*p));
  if (!h || h->kind != IR_NODE_ATOM || strcmp(h->text, "copper_workbench_v1"))
    return 0;
  for (const IRNode *f = h->next; f; f = f->next) {
    const IRNode *k = ir_list_head(f), *v = ir_child_at(f, 1);
    if (!k || k->kind != IR_NODE_ATOM || !v || v->kind != IR_NODE_STRING ||
        ir_list_length(f) != 2)
      return 0;
    int i = idx(k->text);
    if (i < 0 || p->v[i] || !*v->text)
      return 0;
    p->v[i] = v->text;
  }
  return 1;
}
static int set_value(Plan *p, Arena *a, int i, const char *value) {
  if (!strcmp(value, "-")) {
    p->v[i] = NULL;
    return 1;
  }
  if (i < 0 || !*value)
    return 0;
  if (is_path(i)) {
    char path[FS_PATH_MAX];
    if (fs_path_absolute(path, sizeof(path), value) != FS_OK ||
        !fs_file_exists(path)) {
      fprintf(stderr, "Input not found: %s\n", value);
      return 0;
    }
    size_t n = strlen(path) + 1;
    char *copy = arena_alloc(a, n);
    if (!copy)
      return 0;
    memcpy(copy, path, n);
    p->v[i] = copy;
  } else
    p->v[i] = value;
  return 1;
}
static int fingerprint(const Workspace *w, const Plan *p, char out[65]) {
  FsSha256 h;
  fs_sha256_init(&h);
  unsigned char d[32];
  if (fs_sha256_file(w->plan, d) != FS_OK)
    return 0;
  fs_sha256_update(&h, d, 32);
  for (size_t i = 0; i < NK; i++)
    if (p->v[i] && is_path((int)i)) {
      if (fs_sha256_file(p->v[i], d) != FS_OK)
        return 0;
      fs_sha256_update(&h, d, 32);
    }
  const char *local[] = {".copper/catalogues/kicad.parts.sx",
                         ".copper/catalogues/effective.parts.sx",
                         ".copper/catalogues/roots.sx"};
  for (size_t i = 0; i < sizeof(local) / sizeof(local[0]); i++) {
    char file[FS_PATH_MAX];
    if (!join(file, w->project, local[i]))
      return 0;
    if (fs_file_exists(file)) {
      if (fs_sha256_file(file, d) != FS_OK)
        return 0;
      fs_sha256_update(&h, d, 32);
    }
  }
  fs_sha256_final(&h, d);
  fs_sha256_hex(d, out);
  return 1;
}
static int save_state(const Workspace *w, const State *s) {
  char b[512];
  int n = snprintf(b, sizeof(b), "WB2 %s %d", s->fingerprint, s->next);
  if (n < 0 || (size_t)n >= sizeof(b))
    return 0;
  size_t used = (size_t)n;
  for (int i = 0; i < STAGES; i++) {
    n = snprintf(b + used, sizeof(b) - used, " %d", s->code[i]);
    if (n < 0 || (size_t)n >= sizeof(b) - used)
      return 0;
    used += (size_t)n;
  }
  b[used++] = '\n';
  return fs_write_file_atomic_replace(w->state, b, used) == FS_OK;
}
static int load_state(const Workspace *w, State *s) {
  FILE *f = wb_fopen(w->state, "rb");
  if (!f)
    return 0;
  char magic[8], extra;
#if defined(_MSC_VER)
  int header_fields =
      fscanf_s(f, "%7s %64s %d", magic, (unsigned)sizeof(magic), s->fingerprint,
               (unsigned)sizeof(s->fingerprint), &s->next);
#else
  int header_fields = fscanf(f, "%7s %64s %d", magic, s->fingerprint, &s->next);
#endif
  int ok = header_fields == 3 && !strcmp(magic, "WB2") &&
           strlen(s->fingerprint) == 64 && s->next >= 0 && s->next <= STAGES;
  for (int i = 0; i < STAGES && ok; i++)
    ok = WB_FSCANF(f, "%d", &s->code[i]) == 1 && s->code[i] >= -1 &&
         s->code[i] <= 3 && ((i < s->next) == (s->code[i] >= 0));
  if (ok && WB_FSCANF(f, " %c", &extra WB_SCAN_CHAR_BUFFER_SIZE(&extra)) == 1)
    ok = 0;
  fclose(f);
  return ok;
}
static const char *verdict(int c) {
  return c < 0    ? "PENDING"
         : c == 0 ? "PASS (stage scope)"
         : c == 1 ? "FAIL"
         : c == 2 ? "UNVERIFIED/BLOCKED"
                  : "SKIPPED";
}
static void status(const State *s) {
  puts("\n COPPER / ENGINEERING WORKBENCH\n "
       "-----------------------------------------------");
  for (int i = 0; i < STAGES; i++)
    printf(" %02d  %-15s %s\n", i + 1, names[i], verdict(s->code[i]));
  puts(" -----------------------------------------------\n Manufacturing "
       "readiness: NOT CERTIFIED\n");
}
static int spawn(const char *exe, const char *const *args) {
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
  int st;
  while (waitpid(child, &st, 0) < 0) {
    if (errno != EINTR)
      return 1;
  }
  return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : 1;
#endif
}
static int intent_check(const char *path) {
  if (!path)
    return 3;
  Arena a;
  arena_init(&a, 65536);
  const unsigned char *b;
  size_t n;
  CopperR3Intent r;
  CopperR3Error e = {0};
  int rc = 2;
  if (fs_read_file_arena(&a, path, &b, &n) == FS_OK &&
      copper_r3_parse(&a, (const char *)b, n, &r, &e) == COPPER_R3_OK) {
    CopperR3Readiness rd = copper_r3_readiness(&r);
    printf("R3: %s | %zu requirements, %zu constraints, %zu assumptions, %zu "
           "clarifications\n",
           copper_r3_readiness_name(rd), r.requirement_count,
           r.constraint_count, r.assumption_count, r.clarification_count);
    rc = rd == COPPER_R3_READY ? 0 : 2;
  } else
    fprintf(stderr, "Intent rejected: %s / %s\n", e.field ? e.field : "file",
            e.message ? e.message : "invalid");
  arena_destroy(&a);
  return rc;
}
/* Resolve compiler outputs from typed Design State, not stdout or guessed
 * paths. */
static int candidate_files(const char *project, char sch[FS_PATH_MAX],
                           char pcb[FS_PATH_MAX]) {
  Arena a;
  arena_init(&a, 65536);
  CopperProject p;
  CopperDesignState s = {0};
  CopperArtifactView v;
  int ok = 0;
  if (copper_project_open(&a, project, &p, NULL) != COPPER_PROJECT_OK ||
      copper_design_state_open(&s, &p, false, NULL) != COPPER_DESIGN_STATE_OK)
    goto done;
  if (!copper_design_state_has_candidate(&s))
    goto close;
  if (copper_design_state_get_artifact(&s, COPPER_DESIGN_STATE_CANDIDATE,
                                       "r4.schematic", &v,
                                       NULL) != COPPER_DESIGN_STATE_OK ||
      !v.path || fs_path_absolute(sch, FS_PATH_MAX, v.path) != FS_OK)
    goto close;
  if (copper_design_state_get_artifact(&s, COPPER_DESIGN_STATE_CANDIDATE,
                                       "r4.board", &v,
                                       NULL) != COPPER_DESIGN_STATE_OK ||
      !v.path || fs_path_absolute(pcb, FS_PATH_MAX, v.path) != FS_OK)
    goto close;
  ok = fs_file_exists(sch) && fs_file_exists(pcb);
close:
  copper_design_state_close(&s);
done:
  arena_destroy(&a);
  return ok;
}
static int record_generated(const Workspace *w, const char *sch,
                            const char *pcb, int write) {
  char p[FS_PATH_MAX], h1[65], h2[65], buf[132];
  if (!join(p, w->run, "compiled.sha256") ||
      fs_sha256_file_hex(sch, h1) != FS_OK ||
      fs_sha256_file_hex(pcb, h2) != FS_OK)
    return 0;
  int n = snprintf(buf, sizeof(buf), "%s\n%s\n", h1, h2);
  if (n < 0 || (size_t)n >= sizeof(buf))
    return 0;
  if (write)
    return fs_write_file_atomic_exclusive(p, buf, (size_t)n) == FS_OK;
  void *b;
  size_t len;
  if (fs_read_file(p, &b, &len) != FS_OK)
    return 0;
  int ok = len == (size_t)n && !memcmp(b, buf, len);
  free(b);
  return ok;
}
static int oracle(const Plan *p, const Workspace *w, const char *kind,
                  const char *input) {
  if (!input)
    return 2;
  char out[FS_PATH_MAX], name[64];
  (void)snprintf(name, sizeof(name), "%s.json", kind);
  if (!join(out, w->run, name) || fs_file_exists(out))
    return 2;
  Arena a;
  arena_init(&a, 4096);
  const char *exe = NULL;
  if (copper_project_find_kicad_cli(&a, get(p, "kicad-cli"), &exe) !=
      COPPER_PROJECT_OK) {
    puts("KiCad CLI unavailable: independent verification blocked.");
    arena_destroy(&a);
    return 2;
  }
  const char *const erc[] = {
      exe,  "sch", "erc", "--format", "json", "--severity-all",
      "-o", out,   input, NULL};
  const char *const drc[] = {exe,
                             "pcb",
                             "drc",
                             "--format",
                             "json",
                             "--severity-all",
                             "--schematic-parity",
                             "-o",
                             out,
                             input,
                             NULL};
  int rc = spawn(exe, !strcmp(kind, "erc") ? erc : drc);
  arena_destroy(&a);
  if (rc || !fs_file_exists(out)) {
    puts("Oracle invocation failed or produced no report.");
    return 2;
  }
  return wb_oracle_report(kind, out);
}
static int board_stage(const Plan *p, const Workspace *w, int stage,
                       const char *pcb) {
  if (!pcb)
    return 2;
  Arena a;
  arena_init(&a, 65536);
  Board b;
  BoardDiag diag;
  int rc = 2;
  char out[FS_PATH_MAX];
  if (board_load_kicad(pcb, &a, &b, &diag) != BOARD_OK) {
    puts("Board load failed.");
    goto done;
  }
  if (stage == 3) {
    CopperConnectivityReport r = {0};
    CopperReport f;
    report_init(&f, &a, 262144);
    if (!f.findings || copper_connectivity_analyze(&b, NULL, &a, &f, &r) !=
                           COPPER_CONNECTIVITY_OK)
      goto done;
    printf("Connectivity: %zu pass, %zu fail, %zu unverified, %zu unknown-net "
           "objects\n",
           r.pass_count, r.fail_count, r.unverified_count,
           r.unknown_net_object_count);
    size_t n;
    char *json = report_to_json(&f, &n);
    if (json && join(out, w->run, "connectivity.json") &&
        fs_write_file_atomic_exclusive(out, json, n) == FS_OK)
      rc = r.fail_count ? 1
                        : (r.unverified_count || r.invalid_input_count ||
                                   r.unknown_net_object_count || !r.count
                               ? 2
                               : 0);
    free(json);
  }
  if (stage == 5) {
    const char *rules = get(p, "rules");
    if (!rules) {
      puts("No offline fabrication rule profile selected.");
      goto done;
    }
    time_t now = time(NULL);
    struct tm *utc = gmtime(&now);
    char date[11];
    if (!utc || !strftime(date, sizeof(date), "%Y-%m-%d", utc))
      goto done;
    FabRuleSet rs;
    FabStatus fs = fab_rules_load(rules, &a, date, 90, &rs);
    if (fs != FAB_OK) {
      printf("Rules rejected: %s\n", fab_status_name(fs));
      goto done;
    }
    CopperReport f;
    report_init(&f, &a, 262144);
    DfmOptions opt = {rs.default_copper_oz_x10, rs.default_edge, false,
                      rs.default_mask_color};
    if (!f.findings || dfm_check_board(&b, &diag, &rs, &opt, &a, &f) != DFM_OK)
      goto done;
    size_t n;
    char *json = report_to_json(&f, &n);
    if (json && join(out, w->run, "dfm.json") &&
        fs_write_file_atomic_exclusive(out, json, n) == FS_OK) {
      printf("DFM: %zu pass, %zu fail, %zu unverified, %zu warnings\n",
             f.pass_count, f.fail_count, f.unverified_count, f.warning_count);
      rc =
          f.fail_count
              ? 1
              : (report_overall(&f) == REPORT_PASS && !f.warning_count ? 0 : 2);
    }
    free(json);
  }

  if (stage == 6) {
    const char *t = get(p, "thickness-nm");
    const char *temp = get(p, "temperature-mc");

    if (!t) {
      puts("Specify measured/profile copper thickness in nm.");
      goto done;
    }

    char *end = NULL;
    long long thick = strtoll(t, &end, 10);

    if (end == NULL || end == t || *end != '\0' || thick <= 0) {
      puts("Specify measured/profile copper thickness in nm.");
      goto done;
    }

    long tc = 20000;

    if (temp) {
      end = NULL;
      tc = strtol(temp, &end, 10);

      if (end == NULL || end == temp || *end != '\0' || tc < INT32_MIN ||
          tc > INT32_MAX) {
        puts("Invalid temperature-mc value.");
        goto done;
      }
    }
    CopperPcbPhysicsConfig cfg;
    copper_pcb_physics_config_init(&cfg);
    cfg.temperature_milli_c = (int32_t)tc;
    for (size_t i = 0; i < b.layer_count; i++)
      if (board_layer_is_copper(b.layers[i].id))
        cfg.copper_thickness_nm_by_layer[b.layers[i].id] = (G2Nm)thick;
    CopperPcbPhysicsReport r;
    if (copper_pcb_physics_analyze_board_tracks(&b, &a, &cfg, &r) !=
        COPPER_PCB_PHYSICS_OK)
      goto done;
    char dummy[1];
    size_t n = copper_pcb_physics_format_text(&r, pcb, dummy, sizeof(dummy));
    if (n == SIZE_MAX)
      goto done;
    char *text = arena_alloc(&a, n + 1);
    if (text && copper_pcb_physics_format_text(&r, pcb, text, n + 1) == n &&
        join(out, w->run, "physics.txt") &&
        fs_write_file_atomic_exclusive(out, text, n) == FS_OK) {
      printf("Physics: %zu/%zu straight tracks modeled | %s | resistance-only "
             "coverage\n",
             r.analyzed_track_count, r.track_count,
             copper_pcb_physics_coverage_name(r.coverage));
      rc = r.track_count && r.coverage == COPPER_PCB_PHYSICS_COVERAGE_COMPLETE
               ? 0
               : 2;
    }
  }
done:
  arena_destroy(&a);
  return rc;
}
/* Bind retained report bytes to a checkpoint. Report edits are stale evidence,
 * not a reason to continue from a previously clean stage. */
static int stage_evidence(const Workspace *w, int stage, int code, int write) {
  static const char *const files[STAGES] = {
      NULL,       NULL,       "erc.json",    "connectivity.json",
      "drc.json", "dfm.json", "physics.txt", "dc.csv",
      "ac.csv",   "cam.json"};
  if (!files[stage] || code == 3)
    return 1;
  char report[FS_PATH_MAX], hashfile[FS_PATH_MAX], name[64], actual[65];
  (void)snprintf(name, sizeof(name), "%s.sha256", names[stage]);
  if (!join(report, w->run, files[stage]) || !join(hashfile, w->run, name))
    return 0;
  if (!fs_file_exists(report))
    return code != 0 && !fs_file_exists(hashfile);
  if (fs_sha256_file_hex(report, actual) != FS_OK)
    return 0;
  if (write)
    return fs_write_file_atomic_exclusive(hashfile, actual, 64) == FS_OK;
  void *b;
  size_t len;
  if (fs_read_file(hashfile, &b, &len) != FS_OK)
    return 0;
  int ok = len == 64 && !memcmp(b, actual, 64);
  free(b);
  return ok;
}
static int evidence_current(const Workspace *w, const State *s) {
  for (int i = 0; i < s->next; i++)
    if (!stage_evidence(w, i, s->code[i], 0))
      return 0;
  return 1;
}
static int run(const char *project, Workspace *w, int step) {
  Arena a;
  arena_init(&a, 65536);
  Plan p;
  State s;
  int rc = 2;
  if (!lock(w)) {
    arena_destroy(&a);
    return 2;
  }
  if (!read_plan(w, &a, &p)) {
    puts("No valid plan. Run copper configure first.");
    goto done;
  }
  char fp[65];
  if (!fingerprint(w, &p, fp)) {
    puts("Input missing or unreadable.");
    goto done;
  }
  if (fs_file_exists(w->state)) {
    if (!load_state(w, &s) || strcmp(fp, s.fingerprint) ||
        !evidence_current(w, &s)) {
      puts("Plan/input changed or state corrupt. Reset before rerunning.");
      goto done;
    }
  } else {
    if (fs_directory_exists(w->run) || fs_create_directory(w->run) != FS_OK) {
      puts("Incomplete run directory. Reset before rerunning.");
      goto done;
    }
    memset(&s, 0, sizeof(s));
    for (int i = 0; i < STAGES; i++)
      s.code[i] = -1;
    memcpy(s.fingerprint, fp, 65);
    if (!save_state(w, &s))
      goto done;
  }
  const char *sch = get(&p, "schematic"), *pcb = get(&p, "board");
  char generated_sch[FS_PATH_MAX], generated_pcb[FS_PATH_MAX];
  int compile = get(&p, "compile") && !strcmp(get(&p, "compile"), "yes");
  if (s.next > 1 && s.code[1] == 0 && compile) {
    if (!candidate_files(project, generated_sch, generated_pcb) ||
        !record_generated(w, generated_sch, generated_pcb, 0)) {
      puts("Compiled candidate changed or missing. Reset before rerunning.");
      goto done;
    }
    sch = generated_sch;
    pcb = get(&p, "board") ? get(&p, "board") : generated_pcb;
  }
  if (fs_file_exists(w->stop)) {
    if (fs_remove_tree(w->stop) != FS_OK)
      goto done;
  }
  interrupted = 0;
  void (*old)(int) = signal(SIGINT, on_interrupt);
  int remaining = step ? 1 : STAGES;
  int changed = 0;
  while (s.next < STAGES && remaining-- && !interrupted &&
         !fs_file_exists(w->stop)) {
    int i = s.next, v = 2;
    printf("\n [%02d/%02d] %s\n", i + 1, STAGES, names[i]);
    fflush(stdout);
    if (i == 0)
      v = intent_check(get(&p, "intent"));
    else if (i == 1) {
      if (!compile)
        v = 3;
      else if (s.code[0] != 0 || !get(&p, "config")) {
        puts("Compile requires ready R3 intent and explicit build config.");
      } else {
        char *av[] = {
            "copper",        "build",    (char *)get(&p, "intent"), "--project",
            (char *)project, "--config", (char *)get(&p, "config"), NULL};
        int ret = copper_cli_build_command(7, av);
        if (!ret && candidate_files(project, generated_sch, generated_pcb) &&
            record_generated(w, generated_sch, generated_pcb, 1)) {
          v = 0;
          sch = generated_sch;
          pcb = get(&p, "board") ? get(&p, "board") : generated_pcb;
        } else
          v = 2;
      }
    } else if (i == 2)
      v = oracle(&p, w, "erc", sch);
    else if (i == 4)
      v = oracle(&p, w, "drc", pcb);
    else if (i == 3 || i == 5 || i == 6)
      v = board_stage(&p, w, i, pcb);
    else if (i == 7) {
      char out[FS_PATH_MAX];
      const char *deck = get(&p, "op-deck");
      if (deck && join(out, w->run, "dc.csv"))
        v = wb_op(deck, out);
      else
        v = 3;
    } else if (i == 8) {
      const char *deck = get(&p, "deck"), *ip = get(&p, "input-pos"),
                 *in = get(&p, "input-neg"), *op = get(&p, "output-pos"),
                 *on = get(&p, "output-neg");
      char out[FS_PATH_MAX];
      if (deck && ip && in && op && on && join(out, w->run, "ac.csv"))
        v = wb_ac(deck, ip, in, op, on, out);
      else
        v = 3;
    } else if (i == 9) {
      Arena cli_arena;
      arena_init(&cli_arena, 4096);
      const char *exe = NULL;
      char out_dir[FS_PATH_MAX], report[FS_PATH_MAX];
      if (!pcb || !join(out_dir, w->run, "cam") ||
          !join(report, w->run, "cam.json") ||
          copper_project_find_kicad_cli(&cli_arena, get(&p, "kicad-cli"),
                                        &exe) != COPPER_PROJECT_OK) {
        puts("CAM export blocked: board or KiCad CLI unavailable.");
        v = 2;
      } else {
        v = wb_cam_export_readback(pcb, exe, out_dir, report);
      }
      arena_destroy(&cli_arena);
    }
    if (!stage_evidence(w, i, v, 1)) {
      puts("Evidence hash could not be recorded; reset required.");
      changed = 1;
      break;
    }
    s.code[i] = v;
    s.next++;
    if (!save_state(w, &s)) {
      puts("Checkpoint write failed; run is not resumable safely.");
      break;
    }
    printf(" => %s\n", verdict(v));
    if (!fingerprint(w, &p, fp) || strcmp(fp, s.fingerprint)) {
      puts("Inputs changed during run. Reset required.");
      changed = 1;
      break;
    }
  }
  if (old != SIG_ERR) {
    signal(SIGINT, old);
  }
  status(&s);
  if (interrupted || fs_file_exists(w->stop))
    puts("Paused at a stage boundary. Run or step to continue.");
  rc = s.next == STAGES && !changed ? 0 : 2;
  for (int i = 0; i < s.next; i++)
    if (s.code[i] == 1)
      rc = 1;
    else if (s.code[i] != 0 && rc == 0)
      rc = 2;
done:
  unlock(w);
  arena_destroy(&a);
  return rc;
}
static int reset(Workspace *w) {
  if (!lock(w))
    return 2;
  int rc = 0;
  if (fs_directory_exists(w->run)) {
    char p[FS_PATH_MAX], n[64];
    int ok = 0;
    for (unsigned i = 1; i < 100000; i++) {
      (void)snprintf(n, sizeof(n), "archive-%05u", i);
      if (!join(p, w->root, n))
        break;
      if (!fs_directory_exists(p) && !fs_file_exists(p)) {
        ok = fs_rename_path(w->run, p) == FS_OK;
        break;
      }
    }
    if (!ok)
      rc = 2;
    else
      printf("Run archived: %s\n", p);
  }
  if (fs_file_exists(w->stop) && fs_remove_tree(w->stop) != FS_OK)
    rc = 2;
  unlock(w);
  puts("Native candidate and source CAD files were not changed. Use project "
       "candidate reject explicitly if required.");
  return rc;
}
static int effective_catalogue(const char *project, char file[FS_PATH_MAX]) {
  if (!join(file, project, ".copper/catalogues/effective.parts.sx"))
    return 0;
  if (fs_file_exists(file))
    return 1;
  return join(file, project, ".copper/catalogues/kicad.parts.sx") &&
         fs_file_exists(file);
}
static int project_part_override(const char *project, const char *id,
                                 const char *one) {
  Workspace w;
  if (!setup(&w, project) || !lock(&w))
    return 2;
  Arena a;
  arena_init(&a, 65536);
  int rc = 2;
  char base[FS_PATH_MAX], dir[FS_PATH_MAX], roots[FS_PATH_MAX],
      dest[FS_PATH_MAX], version[FS_PATH_MAX], name[64];
  if (fs_directory_exists(w.run)) {
    puts("Reset the workbench before changing the effective catalogue.");
    goto done;
  }
  if (!effective_catalogue(project, base) ||
      !join(dir, project, ".copper/catalogues") ||
      !join(roots, dir, "roots.sx") || !join(dest, dir, "effective.parts.sx"))
    goto done;
  IRNode *r = ir_parse_file(&a, roots, NULL);
  const IRNode *sr = ir_child_at(ir_list_find(r, "symbols"), 1),
               *fr = ir_child_at(ir_list_find(r, "footprints"), 1);
  PartCatalogue c;
  KicadAssetValidationReport validation;
  if (!sr || !fr || sr->kind != IR_NODE_STRING || fr->kind != IR_NODE_STRING ||
      part_catalogue_parse_file(&a, one, &c, NULL) != PART_CATALOGUE_OK ||
      c.part_count != 1 || strcmp(c.parts[0].id, id) || !c.parts[0].pin_count ||
      !c.parts[0].symbol_id || !c.parts[0].footprint_id ||
      kicad_part_catalogue_validate_paths(
          &a, &c, sr->text, fr->text, &validation, NULL) != KICAD_ASSET_OK ||
      validation.passed_parts != 1) {
    puts("Override rejected: exact replacement ID and compatible local "
         "symbol/pad mapping required.");
    goto done;
  }
  /* Never mutate the raw import or previous effective generations. */
  int available = 0;
  for (unsigned i = 1; i < 100000; i++) {
    (void)snprintf(name, sizeof(name), "effective-v%05u.parts.sx", i);
    if (!join(version, dir, name))
      break;
    if (!fs_file_exists(version)) {
      available = 1;
      break;
    }
  }
  if (!available || wb_catalogue_override(base, one, id, version) != 0)
    goto done;
  void *bytes = NULL;
  size_t length = 0;
  if (fs_read_file(version, &bytes, &length) != FS_OK)
    goto done;
  FsStatus st = fs_write_file_atomic_replace(dest, bytes, length);
  free(bytes);
  if (st != FS_OK)
    goto done;
  printf("Effective catalogue updated: %s\n", dest);
  rc = 0;
done:
  arena_destroy(&a);
  unlock(&w);
  return rc;
}
static void help(void) {
  puts(
      "\n COPPER | EDA engineering workbench\n "
      "==================================\n USER\n  initialize PROJECT "
      "[--symbols DIR --footprints DIR]\n  parts PROJECT QUERY                 "
      "      Search default local CAD catalogue\n  ask PROJECT PROMPT          "
      "              Extract a reviewable requirement draft\n  footprints "
      "PROJECT QUERY                  Search discovered footprint identities\n "
      " part-show PROJECT ID OUT                  Export one editable part "
      "record\n  part-override PROJECT ID RECORD           Validate and "
      "activate one replacement\n  configure PROJECT --schematic FILE --board "
      "FILE --rules FILE [options]\n  run PROJECT | step PROJECT | stop "
      "PROJECT | reset PROJECT\n  dashboard PROJECT                         "
      "Stage verdicts and evidence location\n  skip PROJECT STAGE REASON       "
      "          Explicit diagnostic-only skip (never PASS)\n  CAM is the "
      "final stage: exports KiCad Gerbers/Excellon and parses them.\n  CAM "
      "remains UNVERIFIED until board-to-CAM geometry parity is implemented.\n "
      "ENGINEER\n  "
      "override PROJECT KEY VALUE                Change one plan field after "
      "reset\n  engineer intent FILE.r3.json               Validate canonical "
      "R3 readiness\n  engineer op DECK CSV                       DC node and "
      "branch results\n  engineer ac DECK IN+ IN- OUT+ OUT- CSV     "
      "Differential AC transfer response\n  engineer paths FILE                "
      "        Evaluate supplied electrical paths\n  engineer route-physics "
      "GRAPH OP_DECK BRANCH  Solve minimum-loss legal graph\n  engineer oracle "
      "erc|drc REPORT.json        Inspect native report contents\n  engineer "
      "override-part BASE ONE ID OUT     Replace exactly one native record\n "
      "DEVELOPER\n  dev scan-cad SYMBOLS FOOTPRINTS OUT [SYMBOL_ID]\n  legacy "
      "help                               Existing commands and APIs\n\n Plan "
      "options: --intent, --config, --compile yes, --schematic, --board,\n "
      "--rules, --op-deck, --deck, --input-pos, --input-neg, --output-pos, "
      "--output-neg,\n --thickness-nm, --temperature-mc, --kicad-cli.\n No "
      "command certifies manufacturing readiness.\n");
}
int copper_workbench_dispatch(int argc, char **argv) {
  if (argc < 2 || !strcmp(argv[1], "help") || !strcmp(argv[1], "--help")) {
    help();
    return 0;
  }
  const char *cmd = argv[1];
  if (!strcmp(cmd, "legacy"))
    return -1;
  if (!strcmp(cmd, "engineer")) {
    if (argc == 4 && !strcmp(argv[2], "intent"))
      return intent_check(argv[3]);
    if (argc == 5 && !strcmp(argv[2], "op"))
      return wb_op(argv[3], argv[4]);
    if (argc == 9 && !strcmp(argv[2], "ac"))
      return wb_ac(argv[3], argv[4], argv[5], argv[6], argv[7], argv[8]);
    if (argc == 4 && !strcmp(argv[2], "paths"))
      return wb_path_compare(argv[3]);
    if (argc == 6 && !strcmp(argv[2], "route-physics"))
      return wb_route_physics(argv[3], argv[4], argv[5]);
    if (argc == 5 && !strcmp(argv[2], "oracle"))
      return wb_oracle_report(argv[3], argv[4]);
    if (argc == 7 && !strcmp(argv[2], "override-part"))
      return wb_catalogue_override(argv[3], argv[4], argv[5], argv[6]);
    help();
    return 64;
  }
  if (!strcmp(cmd, "dev") && argc >= 3 && !strcmp(argv[2], "scan-cad"))
    return argc == 6 || argc == 7
               ? wb_catalogue_scan(argv[3], argv[4], argv[5],
                                   argc == 7 ? argv[6] : NULL)
               : 64;
  if (!strcmp(cmd, "initialize")) {
    if (argc < 3)
      return 64;
    Arena a;
    arena_init(&a, 65536);
    KicadAssetRootOptions o = {0};
    KicadAssetRoots r;
    char c[FS_PATH_MAX], d[FS_PATH_MAX];
    o.project_directory = argv[2];
    for (int i = 3; i < argc; i += 2) {
      if (i + 1 >= argc) {
        arena_destroy(&a);
        return 64;
      }
      if (!strcmp(argv[i], "--symbols"))
        o.symbol_root = argv[i + 1];
      else if (!strcmp(argv[i], "--footprints"))
        o.footprint_root = argv[i + 1];
      else {
        arena_destroy(&a);
        return 64;
      }
    }
    int rc = 2;
    if ((o.symbol_root && !fs_directory_exists(o.symbol_root)) ||
        (o.footprint_root && !fs_directory_exists(o.footprint_root)) ||
        !fs_directory_exists(argv[2]) ||
        kicad_asset_roots_discover(&a, &o, &r) != KICAD_DISCOVERY_OK ||
        !r.symbol_root || !r.footprint_root) {
      puts("KiCad symbols and footprints not discovered. Provide explicit "
           "roots.");
    } else if (join(c, argv[2], ".copper") && join(d, c, "catalogues")) {
      printf("Symbols: %s\nFootprints: %s\n", r.symbol_root, r.footprint_root);
      rc = wb_catalogue_scan(r.symbol_root, r.footprint_root, d, NULL);
    }
    arena_destroy(&a);
    return rc;
  }
  if (!strcmp(cmd, "ask")) {
    return argc == 4 ? wb_intake(argv[2], argv[3]) : 64;
  }
  if (!strcmp(cmd, "parts")) {
    char p[FS_PATH_MAX];
    return argc == 4 && effective_catalogue(argv[2], p)
               ? wb_catalogue_search(p, argv[3], 50)
               : 2;
  }
  if (!strcmp(cmd, "footprints")) {
    char p[FS_PATH_MAX];
    return argc == 4 && join(p, argv[2], ".copper/catalogues/footprints.sx")
               ? wb_footprint_search(p, argv[3], 50)
               : 64;
  }
  if (!strcmp(cmd, "part-show")) {
    char p[FS_PATH_MAX];
    return argc == 5 && effective_catalogue(argv[2], p)
               ? wb_catalogue_export_part(p, argv[3], argv[4])
               : 2;
  }
  if (!strcmp(cmd, "part-override"))
    return argc == 5 ? project_part_override(argv[2], argv[3], argv[4]) : 64;
  if (strcmp(cmd, "configure") && strcmp(cmd, "override") &&
      strcmp(cmd, "run") && strcmp(cmd, "step") && strcmp(cmd, "stop") &&
      strcmp(cmd, "reset") && strcmp(cmd, "dashboard") && strcmp(cmd, "skip"))
    return -1;
  if (argc < 3) {
    return 64;
  }
  Workspace w;
  if (!setup(&w, argv[2])) {
    puts("Workspace path invalid.");
    return 2;
  }
  if (!strcmp(cmd, "run") || !strcmp(cmd, "step"))
    return argc == 3 ? run(argv[2], &w, !strcmp(cmd, "step")) : 64;
  if (!strcmp(cmd, "stop")) {
    if (argc != 3)
      return 64;
    FsStatus s = fs_write_file_atomic_replace(w.stop, "pause\n", 6);
    if (s == FS_OK)
      puts("Pause requested at next stage boundary; no process forcibly "
           "killed.");
    return s == FS_OK ? 0 : 2;
  }
  if (!strcmp(cmd, "reset"))
    return argc == 3 ? reset(&w) : 64;
  if (!strcmp(cmd, "dashboard")) {
    if (argc != 3)
      return 64;
    State s;
    Arena a;
    arena_init(&a, 4096);
    Plan p;
    char h[65];
    int valid = load_state(&w, &s) && evidence_current(&w, &s) &&
                read_plan(&w, &a, &p) && fingerprint(&w, &p, h) &&
                !strcmp(h, s.fingerprint);
    if (valid && s.next > 1 && s.code[1] == 0) {
      char sch[FS_PATH_MAX], pcb[FS_PATH_MAX];
      valid = candidate_files(argv[2], sch, pcb) &&
              record_generated(&w, sch, pcb, 0);
    }
    arena_destroy(&a);
    if (!valid) {
      puts("No valid checkpoint, or inputs/candidate changed. Reset required "
           "for stale evidence.");
      return 2;
    }
    status(&s);
    printf("Evidence: %s\n", w.run);
    return 0;
  }
  if (!strcmp(cmd, "skip")) {
    if (argc != 5 || !*argv[4] || !lock(&w))
      return 64;
    State s;
    Arena a;
    arena_init(&a, 4096);
    Plan p;
    char h[65], name[64], file[FS_PATH_MAX];
    int rc = 2;
    if (load_state(&w, &s) && s.next < STAGES &&
        !strcmp(names[s.next], argv[3]) && read_plan(&w, &a, &p) &&
        fingerprint(&w, &p, h) && !strcmp(h, s.fingerprint)) {
      (void)snprintf(name, sizeof(name), "skip-%s.txt", names[s.next]);
      if (join(file, w.run, name) &&
          fs_write_file_atomic_exclusive(file, argv[4], strlen(argv[4])) ==
              FS_OK) {
        s.code[s.next++] = 3;
        if (save_state(&w, &s)) {
          puts("Stage skipped with recorded reason. It remains non-PASS.");
          rc = 0;
        }
      }
    }
    arena_destroy(&a);
    unlock(&w);
    return rc;
  }
  if (!lock(&w)) {
    return 2;
  }
  Arena a;
  arena_init(&a, 4096);
  Plan p = {0};
  int rc = 64;
  if (fs_directory_exists(w.run)) {
    puts("Reset the existing run before changing the plan.");
    rc = 2;
    goto done;
  }
  if (!strcmp(cmd, "override")) {
    if (argc != 5 || !read_plan(&w, &a, &p))
      goto done;
    int k = idx(argv[3]);
    if (k >= 0 && set_value(&p, &a, k, argv[4]) && save_plan(&w, &p, 1))
      rc = 0;
    else
      rc = 2;
  } else {
    for (int i = 3; i < argc; i += 2) {
      if (i + 1 >= argc || strncmp(argv[i], "--", 2))
        goto done;
      int k = idx(argv[i] + 2);
      if (k < 0 || p.v[k] || !set_value(&p, &a, k, argv[i + 1]))
        goto done;
    }
    if (get(&p, "compile") && !strcmp(get(&p, "compile"), "yes")) {
      char fallback[FS_PATH_MAX];
      if (!get(&p, "config") &&
          join(fallback, w.project, ".copper/build.json") &&
          fs_file_exists(fallback) &&
          !set_value(&p, &a, idx("config"), fallback))
        goto done;
      if (!get(&p, "intent") &&
          join(fallback, w.project, ".copper/intents/design.r3.json") &&
          fs_file_exists(fallback) &&
          !set_value(&p, &a, idx("intent"), fallback))
        goto done;
    }
    if (save_plan(&w, &p, 0))
      rc = 0;
    else
      rc = 2;
  }
  if (!rc)
    printf("Plan saved: %s\n", w.plan);
  else if (rc == 2)
    puts("Plan not written (existing plan or invalid input). Use override for "
         "a single field.");
done:
  arena_destroy(&a);
  unlock(&w);
  return rc;
}
