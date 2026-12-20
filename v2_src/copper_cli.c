#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "IR.h"
#include "board.h"
#include "catalogue_json.h"
#include "connectivity.h"
#include "copper_cli_workflows.h"
#include "copper_design.h"
#include "copper_design_json.h"
#include "copper_project.h"
#include "copper_r3.h"
#include "design_resolution_json.h"
#include "design_resolver.h"
#include "design_state.h"
#include "design_state_integration.h"
#include "dfm_check.h"
#include "engineering_loop.h"
#include "engineering_loop_json.h"
#include "engineering_request.h"
#include "fab_rules.h"
#include "filesystem.h"
#include "jlc_catalogue.h"
#include "kicad_acceptance.h"
#include "kicad_asset_resolver.h"
#include "kicad_catalogue_extract.h"
#include "kicad_assets.h"
#include "kicad_design_compiler.h"
#include "netlist_kicad.h"
#include "optimization_loop.h"
#include "optimization_loop_json.h"
#include "part_catalogue.h"
#include "pcb_physics.h"
#include "placer.h"
#include "report.h"
#include "router.h"
#include "schematic.h"
#include "topology.h"
#include "topology_json.h"
#include "workbench_cli.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <process.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define CLI_PATH_MAX FS_PATH_MAX

static bool cli_load_board(const char *path, Arena *arena, Board *board,
                           BoardDiag *diag);
static bool cli_parse_positive_nm(const char *text, G2Nm *out);
static bool cli_parse_size_value(const char *text, size_t *out);
static bool cli_has_flag(int argc, char **argv, const char *name);
static bool cli_ensure_parent_directory(const char *file_path);

static bool cli_copy_environment_value(const char *name, char *out,
                                       size_t capacity) {
  if (!name || !out || capacity == 0)
    return false;
  out[0] = '\0';
#ifdef _WIN32
  char *value = NULL;
  size_t value_size = 0;
  if (_dupenv_s(&value, &value_size, name) != 0 || value == NULL) {
    free(value);
    return false;
  }
  size_t length = strlen(value);
  bool fits = length < capacity;
  if (fits)
    memcpy(out, value, length + 1u);
  free(value);
  return fits;
#else
  const char *value = getenv(name);
  if (value == NULL)
    return false;
  size_t length = strlen(value);
  if (length >= capacity)
    return false;
  memcpy(out, value, length + 1u);
  return true;
#endif
}

static void print_usage(void) {
  puts("Copper V2 — deterministic PCB engineering core");
  puts("");
  puts("User commands:");
  puts("  copper build [R3_INTENT.json] [--project DIR] [--config FILE] "
       "[--catalogue-csv FILE.csv]...");
  puts("    CSV options: [--csv-delimiter comma|semicolon|tab] [--csv-map "
       "field=header]...");
  puts("  copper status [--project DIR]");
  puts("  copper report [--project DIR]");
  puts("  copper debug [all|parts|topology|circuit|mna|board] [--project DIR]");
  puts("  copper check <board.kicad_pcb>");
  puts("  copper explain <evidence-key|artifact-key> [--project DIR]");
  puts("  copper python detect");
  puts("  copper workbench help|initialize|configure|run|step|dashboard|reset");
  puts("    Reviewable existing-board workflow; diagnostics never certify fabrication.");
  puts("  copper manus configure|status|logout");
  puts("  copper manus run --project DIR (--prompt TEXT | --prompt-file FILE) "
       "[--source FILE]... [--models-file FILE] [--symbols-root DIR "
       "--footprints-root DIR] [--board-size 50x30mm] [--profile standard|lite|max]");
  puts("  copper manus inspect --project DIR");
  puts("  copper manus build --project DIR [--accept-inferred-kicad-maps] "
       "(explicitly starts native build after review)");
  puts("  copper assets map-catalogue FILE.json --symbols-root DIR "
       "--footprints-root DIR --out FILE.json");
  puts("  copper design validate-intent --intent R3.json");
  puts("  copper design export-json --intent R3.json --out DESIGN.json");
  puts("  copper user board-inspect <board.kicad_pcb>");
  puts("  copper user physics board <board.kicad_pcb> [--copper-thickness-nm "
       "N] [--temperature-milli-c N] [--report FILE] [--project PROJECT_DIR]");
  puts("  copper user parts-used <board.kicad_pcb> [--catalogue FILE.parts] "
       "[--jlc-catalogue FILE.jlc] [--jlc-max-age-days N]");
  puts("  copper user dfm-check <board.kicad_pcb> --rules FILE.rules "
       "[--copper-oz 1|2|2.5|3.5|4.5] [--edge routed|vcut] [--mask-color "
       "green|red|yellow|blue|purple|black|white] [--report FILE] [--json "
       "FILE.json] [--project "
       "PROJECT_DIR]");
  puts("  copper user manufacturing-instructions <board.kicad_pcb> --rules "
       "FILE.rules --out FILE.md [--copper-oz 1|2|2.5|3.5|4.5] [--edge "
       "routed|vcut] [--mask-color green|red|yellow|blue|purple|black|white] "
       "[--project PROJECT_DIR]");
  puts("");
  puts("Project / design-state commands:");
  puts(
      "  copper project create <parent-dir> <project-name> [--kicad-cli PATH]");
  puts("  copper project attach <project-dir>");
  puts("  copper project status <project-dir>");
  puts("  copper project report <project-dir> [--snapshot committed|candidate] "
       "[--out FILE]");
  puts("  copper project candidate create|commit|reject [project-dir]");
  puts("  copper project refresh <project-dir> [--snapshot "
       "committed|candidate]");
  puts("");
  puts("Design commands:");
  puts("  copper design compile --intent FILE.json --out PARENT_DIR "
       "--symbols-root DIR --footprints-root DIR [--max-components N]");
  puts("  copper design import <project-directory> [--out FILE] [--netlist "
       "FILE] [--report FILE] [--manifest FILE] [--strict-parity]");
  puts("  copper design resolve-part <parts.sx> [--part-id ID | --kind "
       "R|C|L|D|Q|M|U|J|S] [--mpn MPN] [--text QUERY] [--out design.json]");
  puts("  copper user connectivity <board.kicad_pcb> [--net-purpose "
       "NET=FUNCTIONAL|POWER|TEST_POINT|RESERVED|UNSPECIFIED]... [--report "
       "FILE.txt] [--json FILE.json]");
  puts("  copper user place-grid <board.kicad_pcb> --out PLACED.kicad_pcb "
       "--grid-nm N [--component-gap-nm N] [--edge-clearance-nm N]");
  puts("  copper user route <board.kicad_pcb> --out ROUTED.kicad_pcb --grid-nm "
       "N --trace-width-nm N --clearance-nm N --edge-clearance-nm N [--layer "
       "F.Cu|B.Cu|auto] [--via-size-nm N --via-drill-nm N --via-cost N "
       "--max-expansions N] [--allow-partial] [--net-order "
       "fewest-terminals-first|highest-fanout-first]");
  puts("  Route retries: --layer auto --route-passes 1..16 (bounded global "
       "restarts)");
  puts("  Coupled engineering preview: --route-closure --routed-out FILE "
       "--route-passes N --via-size-nm N --via-drill-nm N "
       "--max-voltage-delta-v V --max-copper-loss-w W --copper-oz-x10 N "
       "--post-layout-copper-thickness-nm N --post-layout-plating-thickness-nm "
       "N");

  puts("  copper design \"<human requirements>\" "
       "[--project DIR] [--source FILE]... [--out FILE]");

  puts("  copper user design prompt \"<human requirements>\" "
       "[--project DIR] [--source FILE]... [--out FILE]");

  puts("    --source may be repeated; each path may be absolute or "
       "relative to the workspace.");

  puts("  copper user topology show <design.kicad_sch> --netlist "
       "<fresh.kicad_net> [--out topology.json]");
  puts("  copper dev topology build <design.kicad_sch> --netlist "
       "<fresh.kicad_net> --out topology.json");
  puts("  copper dev topology validate <design.kicad_sch> --netlist "
       "<fresh.kicad_net>");
  puts("  copper dev engineering run <design.kicad_sch> --netlist FILE "
       "--catalogue FILE.parts [--project PROJECT_DIR] [--part REF=ID] "
       "[--voltage-source REF=PIN+,PIN-:V] [--board FILE --rules FILE] "
       "[--propose-placement] [--propose-routes] [--post-layout-mna "
       "--post-layout-copper-thickness-nm N "
       "[--post-layout-plating-thickness-nm N]] [--debug-mna] [--out "
       "design.json]");
  puts("  copper user engineering run <design.kicad_sch> --netlist FILE "
       "--catalogue FILE.parts [--project PROJECT_DIR] [--part REF=ID] "
       "[--voltage-source REF=PIN+,PIN-:V] [--board FILE --rules FILE] "
       "[--propose-placement] [--propose-routes] [--post-layout-mna "
       "--post-layout-copper-thickness-nm N "
       "[--post-layout-plating-thickness-nm N]] [--debug-mna] [--out "
       "design.json]");
  puts("  copper user optimize evaluate <board.kicad_pcb> --rules FILE --today "
       "YYYY-MM-DD --copper-oz-x10 N --edge routed|vcut [--step-nm N "
       "--component-gap-nm N --move-edge-clearance-nm N] [--propose-routes "
       "--route-grid-nm N --trace-width-nm N --clearance-nm N "
       "--route-edge-clearance-nm N] [--max-candidates N] [--out "
       "optimization.json]");
  puts("  copper user optimize apply <board.kicad_pcb> --candidate-id HEX "
       "[same evaluation options] [--project PROJECT_DIR] --out action.json");
  puts("      [--user-catalogue FILE.parts] [--supplier-catalogue FILE.parts] "
       "[--source user|supplier|kicad]");
  puts("      [--symbol-root DIR] [--footprint-root DIR] [--copper-asset-root "
       "DIR] [--project-root DIR]");
  puts("      [--sym-lib-table FILE] [--fp-lib-table FILE]");
  puts("");
  puts("Developer commands:");
  puts("  copper dev board inspect <board.kicad_pcb>");
  puts("  copper dev board validate <board.kicad_pcb>");
  puts("  copper dev rules validate <FILE.rules>");
  puts("  copper dev optimize evaluate <board.kicad_pcb> --rules FILE --today "
       "YYYY-MM-DD --copper-oz-x10 N --edge routed|vcut [--step-nm N "
       "--component-gap-nm N --move-edge-clearance-nm N] [--propose-routes "
       "--route-grid-nm N --trace-width-nm N --clearance-nm N "
       "--route-edge-clearance-nm N] [--max-candidates N] [--out "
       "optimization.json]");
  puts("  copper dev optimize apply <board.kicad_pcb> --candidate-id HEX "
       "--rules FILE --today YYYY-MM-DD --copper-oz-x10 N --edge routed|vcut "
       "[--project PROJECT_DIR] --out action.json");
  puts("  copper dev optimize run <board.kicad_pcb> --policy greedy "
       "--iterations N --rules FILE --today YYYY-MM-DD --copper-oz-x10 N "
       "--edge routed|vcut --out optimization-run.json");
  puts("");
  puts("Existing asset/catalogue commands:");
  puts("  copper assets context --prompt-file FILE --symbols-root DIR "
       "--footprints-root DIR --out FILE.json");
  puts("  copper assets map-catalogue FILE.json --symbols-root DIR "
       "--footprints-root DIR --out FILE.json");
  puts("  copper assets inspect-symbol <library.kicad_sym> [symbol-name]");
  puts("  copper assets inspect-footprint <footprint.kicad_mod>");
  puts("  copper assets import-symbol-library <nickname> <library.kicad_sym> "
       "--root DIR");
  puts("  copper assets import-footprint-library <nickname> <library.pretty> "
       "--root DIR");
  puts("  copper assets import-kicad <symbols-dir> <footprints-dir> --root "
       "DIR");
  puts("  copper catalogue create <file.parts>");
  puts("  copper user reconcile-nc BOARD --schematic SCH --netlist NET --out "
       "PCB");
  puts("  copper user oracle-check --erc ERC.json --drc DRC.json "
       "[--require-parity]");
  puts("  copper catalogue import-csv FILE.csv --out FILE.json [--delimiter "
       "comma|semicolon|tab] [--map FIELD=HEADER]...");
  puts("  copper catalogue validate <file.parts> [--symbols-root DIR "
       "--footprints-root DIR]");
  puts("  copper catalogue install <file.parts> --scope project|user "
       "[--project-root DIR] [--user-root DIR]");
  puts("  copper catalogue list --scope project|user [--project-root DIR] "
       "[--user-root DIR]");
  puts("  copper catalogue resolve <part-id> [--project-root DIR] "
       "[--user-root DIR] [--bundled-root DIR]");
  puts("");
  puts("Environment: COPPER_HOME, COPPER_PROJECT, COPPER_FAB_RULES");
  puts("All engineering geometry is integer nanometres internally; CLI "
       "displays millimetres.");
}

static const char *cli_option_value(int argc, char **argv, const char *name) {
  for (int i = 0; i + 1 < argc; ++i)
    if (strcmp(argv[i], name) == 0)
      return argv[i + 1];
  return NULL;
}

/* Copper's design-intent names are unqualified, while KiCad root-sheet
 * nets are stored on the PCB with a single leading slash (for example,
 * VIN in intent becomes /VIN in the board). Accept either spelling at
 * the CLI boundary; keep the Board model's canonical KiCad name unchanged. */
static bool cli_board_net_name_matches(const char *board_name,
                                       const char *requested_name) {
  if (!board_name || !requested_name || !requested_name[0])
    return false;
  if (strcmp(board_name, requested_name) == 0)
    return true;
  return board_name[0] == '/' && board_name[1] != '\0' &&
         strcmp(board_name + 1, requested_name) == 0;
}

static bool cli_parse_net_purpose(const char *text, CopperNetPurpose *out) {
  if (!text || !out)
    return false;
  if (strcmp(text, "FUNCTIONAL") == 0 || strcmp(text, "functional") == 0)
    *out = COPPER_NET_PURPOSE_FUNCTIONAL;
  else if (strcmp(text, "POWER") == 0 || strcmp(text, "power") == 0)
    *out = COPPER_NET_PURPOSE_POWER;
  else if (strcmp(text, "TEST_POINT") == 0 || strcmp(text, "test_point") == 0)
    *out = COPPER_NET_PURPOSE_TEST_POINT;
  else if (strcmp(text, "RESERVED") == 0 || strcmp(text, "reserved") == 0)
    *out = COPPER_NET_PURPOSE_RESERVED;
  else if (strcmp(text, "UNSPECIFIED") == 0 || strcmp(text, "unspecified") == 0)
    *out = COPPER_NET_PURPOSE_UNSPECIFIED;
  else
    return false;
  return true;
}

static int command_user_connectivity(int argc, char **argv) {
  if (argc < 4)
    return 64;
  const char *board_path = argv[3];
  const char *text_path = cli_option_value(argc, argv, "--report");
  const char *json_path = cli_option_value(argc, argv, "--json");
  Arena arena;
  Board board = {0};
  BoardDiag board_diag = {0};
  if (!cli_load_board(board_path, &arena, &board, &board_diag))
    return 2;
  CopperNetConnectivityPolicy *policies =
      (CopperNetConnectivityPolicy *)arena_alloc_array(
          &arena, sizeof(*policies), board.net_count ? board.net_count : 1u);
  if (!policies) {
    arena_destroy(&arena);
    return 2;
  }
  size_t policy_count = 0;
  for (int i = 4; i + 1 < argc; ++i) {
    if (strcmp(argv[i], "--net-purpose") != 0)
      continue;
    const size_t assignment_length = strlen(argv[i + 1]);
    char *assignment = (char *)arena_alloc(&arena, assignment_length + 1u);
    if (!assignment) {
      arena_destroy(&arena);
      return 2;
    }
    memcpy(assignment, argv[i + 1], assignment_length);
    assignment[assignment_length] = '\0';
    char *equal = strchr(assignment, '=');
    if (!equal || equal == assignment || equal[1] == '\0') {
      fprintf(stderr, "ERROR: --net-purpose expects "
                      "NET=FUNCTIONAL|POWER|TEST_POINT|RESERVED|UNSPECIFIED\n");
      arena_destroy(&arena);
      return 64;
    }
    *equal++ = '\0';
    CopperNetConnectivityPolicy policy;
    memset(&policy, 0, sizeof(policy));
    CopperNetPurpose purpose;
    if (!cli_parse_net_purpose(equal, &purpose)) {
      fprintf(stderr, "ERROR: unknown net purpose '%s'\n", equal);
      arena_destroy(&arena);
      return 64;
    }
    const BoardNet *found = NULL;
    for (size_t ni = 0; ni < board.net_count; ++ni)
      if (cli_board_net_name_matches(board.nets[ni].name, assignment)) {
        found = &board.nets[ni];
        break;
      }
    if (!found) {
      fprintf(stderr, "ERROR: net '%s' does not exist on board\n", assignment);
      arena_destroy(&arena);
      return 64;
    }
    for (size_t pi = 0; pi < policy_count; ++pi)
      if (policies[pi].net_id == found->id) {
        fprintf(stderr, "ERROR: duplicate --net-purpose for net '%s'\n",
                assignment);
        arena_destroy(&arena);
        return 64;
      }
    if (policy_count >= board.net_count) {
      arena_destroy(&arena);
      return 64;
    }
    policies[policy_count++] =
        (CopperNetConnectivityPolicy){found->id, purpose};
    ++i;
  }
  CopperConnectivityOptions options = {policies, policy_count};
  size_t finding_capacity = board.net_count + board.track_count +
                            board.via_count + board.pad_count + 8u;
  CopperReport findings;
  report_init(&findings, &arena, finding_capacity);
  CopperConnectivityReport result = {0};
  CopperConnectivityStatus status =
      copper_connectivity_analyze(&board, &options, &arena, &findings, &result);
  if (status != COPPER_CONNECTIVITY_OK) {
    fprintf(stderr, "ERROR: connectivity analysis failed: %d\n", (int)status);
    arena_destroy(&arena);
    return 2;
  }
  size_t text_capacity = 4u * 1024u * 1024u;
  char *text = (char *)arena_alloc(&arena, text_capacity);
  if (!text) {
    arena_destroy(&arena);
    return 2;
  }
  size_t text_length =
      report_format_text(&findings, board_path, text, text_capacity);
  if (text_length >= text_capacity) {
    arena_destroy(&arena);
    return 2;
  }
  printf("COPPER CONNECTIVITY REPORT\nNet count: %zu\nPads: %zu  Tracks: %zu  "
         "Vias: %zu\n",
         result.count, board.pad_count, board.track_count, board.via_count);
  printf("PASS: %zu  FAIL: %zu  UNVERIFIED: %zu  NOT_APPLICABLE: %zu  "
         "INVALID_INPUT: %zu  WARNINGS: %zu\n",
         result.pass_count, result.fail_count, result.unverified_count,
         result.not_applicable_count, result.invalid_input_count,
         result.warning_count);
  for (size_t i = 0; i < result.count; ++i) {
    const CopperNetConnectivity *net = &result.nets[i];
    printf("[%s] %s reason=%s pads=%zu pad_components=%zu "
           "conductor_components=%zu orphan_components=%zu unsupported=%zu\n",
           report_status_name(net->status),
           net->net_name ? net->net_name : "(unnamed)",
           net->reason_code ? net->reason_code : "UNKNOWN", net->pad_count,
           net->pad_components, net->connected_components,
           net->orphan_conductor_components, net->unsupported_objects);
  }
  if (text_path &&
      fs_write_file_atomic_replace(text_path, text, text_length) != FS_OK) {
    fprintf(stderr, "ERROR: could not write text report: %s\n", text_path);
    arena_destroy(&arena);
    return 2;
  }
  if (json_path) {
    size_t json_length = 0;
    char *json = report_to_json(&findings, &json_length);
    if (!json ||
        fs_write_file_atomic_replace(json_path, json, json_length) != FS_OK) {
      fprintf(stderr, "ERROR: could not write JSON report: %s\n", json_path);
      free(json);
      arena_destroy(&arena);
      return 2;
    }
    free(json);
  }
  if (text_path)
    printf("TXT report: %s\n", text_path);
  if (json_path)
    printf("JSON report: %s\n", json_path);
  puts("Connectivity analysis completed; verdicts are recorded in reports.");
  bool strict_exit = false;
  for (int i = 4; i < argc; ++i)
    if (strcmp(argv[i], "--strict-exit") == 0)
      strict_exit = true;
  int exit_code =
      strict_exit && (result.fail_count || result.unverified_count ||
                      result.invalid_input_count)
          ? 3
          : 0;
  arena_destroy(&arena);
  return exit_code;
}

int copper_cli_user_connectivity_bridge(int argc, char **argv) {
  return command_user_connectivity(argc, argv);
}

static const CopperNetConnectivity *
cli_connectivity_net_by_id(const CopperConnectivityReport *report,
                           uint32_t net_id) {
  if (!report)
    return NULL;
  for (size_t i = 0; i < report->count; ++i)
    if (report->nets[i].net_id == net_id)
      return &report->nets[i];
  return NULL;
}

static bool cli_sub_i64(G2Nm a, G2Nm b, G2Nm *out) {
  if (!out || b == INT64_MIN)
    return false;
  if ((b > 0 && a < INT64_MIN + b) || (b < 0 && a > INT64_MAX + b))
    return false;
  *out = a - b;
  return true;
}

static bool cli_add_i64(G2Nm a, G2Nm b, G2Nm *out) {
  if (!out || (b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
    return false;
  *out = a + b;
  return true;
}

static bool cli_parse_nonnegative_nm(const char *text, G2Nm *out) {
  if (!text || !out || !text[0])
    return false;
  char *end = NULL;
  errno = 0;
  long long value = strtoll(text, &end, 10);
  if (errno == ERANGE || !end || end == text || *end != '\0' || value < 0)
    return false;
  *out = (G2Nm)value;
  return true;
}

static const char *cli_router_status_label(RouterStatus status) {
  switch (status) {
  case ROUTER_OK:
    return "OK";
  case ROUTER_ERR_ARGUMENT:
    return "ARGUMENT";
  case ROUTER_ERR_MEMORY:
    return "MEMORY";
  case ROUTER_ERR_RANGE:
    return "RANGE";
  case ROUTER_ERR_NO_PATH:
    return "NO_PATH";
  case ROUTER_ERR_UNVERIFIED:
    return "UNVERIFIED";
  case ROUTER_ERR_GEOMETRY:
    return "GEOMETRY";
  case ROUTER_ERR_LIMIT:
    return "LIMIT";
  case ROUTER_ERR_SKIPPED:
    return "SKIPPED";
  default:
    return "UNKNOWN";
  }
}

static int32_t cli_route_priority(const Board *board, uint32_t net_id,
                                  size_t terminal_count,
                                  bool fewest_terminals_first) {
  if (!board || terminal_count == 0u)
    return 0;
  G2Nm min_x = INT64_MAX, min_y = INT64_MAX;
  G2Nm max_x = INT64_MIN, max_y = INT64_MIN;
  for (size_t i = 0u; i < board->pad_count; ++i) {
    const BoardPad *pad = &board->pads[i];
    if (pad->net != net_id)
      continue;
    if (pad->pos.x < min_x)
      min_x = pad->pos.x;
    if (pad->pos.x > max_x)
      max_x = pad->pos.x;
    if (pad->pos.y < min_y)
      min_y = pad->pos.y;
    if (pad->pos.y > max_y)
      max_y = pad->pos.y;
  }
  uint64_t span_nm = 0u;
  if (min_x != INT64_MAX && min_y != INT64_MAX) {
    /* Unsigned subtraction is well-defined modulo 2^64 and represents the
     * non-negative difference for ordered signed endpoints. */
    uint64_t dx = (uint64_t)max_x - (uint64_t)min_x;
    uint64_t dy = (uint64_t)max_y - (uint64_t)min_y;
    span_nm = dx > UINT64_MAX - dy ? UINT64_MAX : dx + dy;
  }
  uint64_t length = span_nm / UINT64_C(100000); /* tenths of a millimetre */
  if (fewest_terminals_first) {
    /* Single-layer constrained-first mode: route two-terminal/small nets
     * before high-fanout nets. Within each terminal-count class, prefer
     * longer spans first. This is intended to reserve scarce corridors for
     * signals before multi-terminal returns. The route planner sorts in
     * descending priority order. It is a heuristic, not global optimization. */
    if (length > UINT64_C(999))
      length = UINT64_C(999);
    uint64_t capped_terminals =
        terminal_count > 999u ? UINT64_C(999) : (uint64_t)terminal_count;
    uint64_t fanout_rank = (UINT64_C(1000) - capped_terminals) * UINT64_C(1000);
    return (int32_t)(fanout_rank + length);
  }

  /* Compatibility mode: route high-fanout nets first, then longer spans. */
  uint64_t fanout = terminal_count > 2000u
                        ? UINT64_C(2000000000)
                        : (uint64_t)terminal_count * UINT64_C(1000000);
  if (length > UINT64_C(999999))
    length = UINT64_C(999999);
  uint64_t score = fanout + length;
  if (score > (uint64_t)INT32_MAX)
    score = (uint64_t)INT32_MAX;
  return (int32_t)score;
}

static bool cli_apply_placement_proposal(Board *board,
                                         const PlacerResult *placement,
                                         Arena *arena) {
  if (!board || !placement || !arena ||
      placement->placement_count != board->footprint_count ||
      (board->footprint_count && !board->footprints) ||
      (board->pad_count && !board->pads) ||
      (board->court_pt_count && !board->court_pts))
    return false;

  BoardFootprint *footprints =
      board->footprint_count
          ? (BoardFootprint *)arena_alloc_array(arena, sizeof(*footprints),
                                                board->footprint_count)
          : NULL;
  BoardPad *pads = board->pad_count
                       ? (BoardPad *)arena_alloc_array(arena, sizeof(*pads),
                                                       board->pad_count)
                       : NULL;
  G2Point *court_pts =
      board->court_pt_count
          ? (G2Point *)arena_alloc_array(arena, sizeof(*court_pts),
                                         board->court_pt_count)
          : NULL;
  if ((board->footprint_count && !footprints) || (board->pad_count && !pads) ||
      (board->court_pt_count && !court_pts))
    return false;
  if (board->footprint_count)
    memcpy(footprints, board->footprints,
           board->footprint_count * sizeof(*footprints));
  if (board->pad_count)
    memcpy(pads, board->pads, board->pad_count * sizeof(*pads));
  if (board->court_pt_count)
    memcpy(court_pts, board->court_pts,
           board->court_pt_count * sizeof(*court_pts));
  board->footprints = footprints;
  board->pads = pads;
  board->court_pts = court_pts;

  for (size_t i = 0u; i < placement->placement_count; ++i) {
    const PlacerPlacement *proposal = &placement->placements[i];
    if (proposal->footprint_index >= board->footprint_count ||
        !proposal->placed)
      return false;
    BoardFootprint *fp = &board->footprints[proposal->footprint_index];
    if (proposal->rotation_mdeg != fp->rot_mdeg)
      return false; /* The current placer does not propose rotations. */
    G2Nm dx, dy;
    if (!cli_sub_i64(proposal->position.x, fp->pos.x, &dx) ||
        !cli_sub_i64(proposal->position.y, fp->pos.y, &dy))
      return false;
    fp->pos = proposal->position;
    for (size_t pi = 0u; pi < board->pad_count; ++pi) {
      BoardPad *pad = &board->pads[pi];
      if (pad->footprint != proposal->footprint_index)
        continue;
      /* Moving custom pad primitives would require translating every
       * primitive shape. Refuse rather than silently leave stale geometry. */
      if (pad->custom_primitive_count != 0u)
        return false;
      if (!cli_add_i64(pad->pos.x, dx, &pad->pos.x) ||
          !cli_add_i64(pad->pos.y, dy, &pad->pos.y))
        return false;
    }
    if ((size_t)fp->first_court > board->court_pt_count ||
        (size_t)fp->court_count > board->court_pt_count - fp->first_court)
      return false;
    for (size_t ci = 0u; ci < fp->court_count; ++ci) {
      G2Point *point = &board->court_pts[fp->first_court + ci];
      if (!cli_add_i64(point->x, dx, &point->x) ||
          !cli_add_i64(point->y, dy, &point->y))
        return false;
    }
  }
  return true;
}

static bool cli_write_board_candidate(const Board *board, Arena *arena,
                                      const char *output_path) {
  if (!board || !arena || !output_path || !output_path[0] ||
      !cli_ensure_parent_directory(output_path))
    return false;
  char *text = NULL;
  size_t text_length = 0u;
  BoardStatus serialize_status =
      board_kicad_serialize_with_tracks(board, arena, &text, &text_length);
  if (serialize_status != BOARD_OK || !text)
    return false;
  FsStatus write_status =
      fs_write_file_atomic_exclusive(output_path, text, text_length);
  ir_string_free(text);
  return write_status == FS_OK;
}

static int command_user_place_grid(int argc, char **argv) {
  if (argc < 4)
    return 64;
  const char *board_path = argv[3];
  const char *output_path = cli_option_value(argc, argv, "--out");
  const char *grid_text = cli_option_value(argc, argv, "--grid-nm");
  const char *gap_text = cli_option_value(argc, argv, "--component-gap-nm");
  const char *edge_text = cli_option_value(argc, argv, "--edge-clearance-nm");
  const char *max_text = cli_option_value(argc, argv, "--max-candidates");
  PlacerOptions options;
  memset(&options, 0, sizeof(options));
  options.grid_pitch_nm = 500000;
  options.component_gap_nm = 500000;
  options.edge_clearance_nm = 500000;
  options.max_candidates = 1000000u;
  if (!output_path ||
      (grid_text &&
       !cli_parse_positive_nm(grid_text, &options.grid_pitch_nm)) ||
      (gap_text &&
       !cli_parse_nonnegative_nm(gap_text, &options.component_gap_nm)) ||
      (edge_text &&
       !cli_parse_nonnegative_nm(edge_text, &options.edge_clearance_nm)) ||
      (max_text && !cli_parse_size_value(max_text, &options.max_candidates)) ||
      options.max_candidates == 0u) {
    fprintf(stderr, "ERROR: place-grid requires --out and valid "
                    "grid/gap/edge/candidate values.\n");
    return 64;
  }
  char input_absolute[FS_PATH_MAX], output_absolute[FS_PATH_MAX];
  if (fs_path_absolute(input_absolute, sizeof(input_absolute), board_path) !=
          FS_OK ||
      fs_path_absolute(output_absolute, sizeof(output_absolute), output_path) !=
          FS_OK ||
      strcmp(input_absolute, output_absolute) == 0) {
    fprintf(stderr,
            "ERROR: placement output must be distinct from the source PCB.\n");
    return 64;
  }

  Arena arena;
  arena_init(&arena, 65536u);
  Board board = {0};
  BoardDiag diag = {0};
  if (!cli_load_board(board_path, &arena, &board, &diag))
    return 2;
  if (diag.inexact_rotations || diag.unsupported_layers || board.track_count ||
      board.arc_track_count || board.via_count || board.zone_count) {
    fprintf(stderr,
            "ERROR: place-grid requires an unrouted board with supported "
            "rotations/layers and no tracks, vias or zones.\n");
    arena_destroy(&arena);
    return 3;
  }

  PlacerResult placement;
  PlacerStatus status = copper_place_grid(&board, &options, &arena, &placement);
  if (status != PLACER_OK) {
    fprintf(stderr, "ERROR: placement incomplete: %s (%d).\n",
            placement.message, (int)status);
    arena_destroy(&arena);
    return 3;
  }
  Board placed = board;
  if (!cli_apply_placement_proposal(&placed, &placement, &arena)) {
    fprintf(stderr, "ERROR: applying placement requires unsupported pad "
                    "geometry or coordinates.\n");
    arena_destroy(&arena);
    return 3;
  }
  BoardDiag placed_diag = {0};
  if (board_validate(&placed, &placed_diag) != BOARD_OK) {
    fprintf(stderr, "ERROR: placed board failed validation: %s.\n",
            placed_diag.message);
    arena_destroy(&arena);
    return 3;
  }
  if (!cli_write_board_candidate(&placed, &arena, output_path)) {
    fprintf(stderr, "ERROR: could not write placed candidate '%s'.\n",
            output_path);
    arena_destroy(&arena);
    return 2;
  }

  Arena verify_arena;
  arena_init(&verify_arena, 65536u);
  Board verified = {0};
  BoardDiag verify_diag = {0};
  BoardStatus load_status =
      board_load_kicad(output_path, &verify_arena, &verified, &verify_diag);
  bool readback_ok = load_status == BOARD_OK &&
                     verified.footprint_count == placed.footprint_count;
  if (readback_ok) {
    for (size_t i = 0u; i < placed.footprint_count; ++i) {
      if (verified.footprints[i].pos.x != placed.footprints[i].pos.x ||
          verified.footprints[i].pos.y != placed.footprints[i].pos.y ||
          verified.footprints[i].rot_mdeg != placed.footprints[i].rot_mdeg) {
        readback_ok = false;
        break;
      }
    }
  }
  if (!readback_ok) {
    fprintf(stderr,
            "ERROR: placement output was written but read-back did not match: "
            "'%s'.\n",
            output_path);
    arena_destroy(&verify_arena);
    arena_destroy(&arena);
    return 3;
  }
  printf(
      "Placement PASS: %zu/%zu footprints legalised; candidates tested=%zu\n",
      placement.placed_count, placement.placement_count,
      placement.candidates_tested);
  printf("Placed PCB: %s\n", output_path);
  puts("Placement method: deterministic first-fit courtyard-grid legalizer. "
       "It does not optimize connectivity, wirelength, thermal behavior, or "
       "EMC.");
  arena_destroy(&verify_arena);
  arena_destroy(&arena);
  return 0;
}

static int command_catalogue_import_csv(int argc, char **argv) {
  if (argc < 4)
    return 64;
  const char *out = cli_option_value(argc, argv, "--out"),
             *separator = cli_option_value(argc, argv, "--delimiter");
  char delim = ',';
  if (separator) {
    if (strcmp(separator, "tab") == 0)
      delim = '\t';
    else if (strcmp(separator, "semicolon") == 0)
      delim = ';';
    else if (strcmp(separator, "comma") != 0)
      return 64;
  }
  const char *maps[64];
  size_t count = 0, rows = 0;
  const char *message = NULL;
  for (int i = 4; i < argc; ++i) {
    if (strcmp(argv[i], "--map") == 0) {
      if (i + 1 >= argc || count == 64)
        return 64;
      maps[count++] = argv[++i];
    } else if (strcmp(argv[i], "--out") == 0 ||
               strcmp(argv[i], "--delimiter") == 0) {
      if (++i >= argc)
        return 64;
    } else
      return 64;
  }
  if (!out || !copper_catalogue_csv_import(argv[3], out, delim, maps, count,
                                           &rows, &message)) {
    fprintf(stderr, "ERROR: %s\n",
            message ? message : "catalogue import-csv requires --out");
    return 2;
  }
  printf("CSV imported: %zu rows -> %s\n%s\n", rows, out, message);
  return 0;
}

static int command_user_route(int argc, char **argv) {
  if (argc < 4)
    return 64;
  const char *board_path = argv[3];
  const char *output_path = cli_option_value(argc, argv, "--out");
  const char *grid_text = cli_option_value(argc, argv, "--grid-nm");
  const char *width_text = cli_option_value(argc, argv, "--trace-width-nm");
  const char *clearance_text = cli_option_value(argc, argv, "--clearance-nm");
  const char *edge_text = cli_option_value(argc, argv, "--edge-clearance-nm");
  const char *layer_text = cli_option_value(argc, argv, "--layer");
  const char *net_order_text = cli_option_value(argc, argv, "--net-order");
  bool two_layer = layer_text && strcmp(layer_text, "auto") == 0;
  const char *via_size_text = cli_option_value(argc, argv, "--via-size-nm");
  const char *via_drill_text = cli_option_value(argc, argv, "--via-drill-nm");
  const char *via_cost_text = cli_option_value(argc, argv, "--via-cost");
  G2Nm via_size = 0, via_drill = 0;
  size_t via_cost = 80;
  if ((two_layer &&
       (!via_size_text || !via_drill_text ||
        !cli_parse_positive_nm(via_size_text, &via_size) ||
        !cli_parse_positive_nm(via_drill_text, &via_drill) ||
        via_size <= via_drill ||
        (via_cost_text &&
         (!cli_parse_size_value(via_cost_text, &via_cost) || !via_cost)))) ||
      (!two_layer && (via_size_text || via_drill_text || via_cost_text))) {
    fprintf(stderr, "ERROR: --layer auto requires valid --via-size-nm and "
                    "--via-drill-nm; via cost is optional.\n");
    return 64;
  }
  bool allow_partial = cli_has_flag(argc, argv, "--allow-partial");
  bool fewest_terminals_first = true;
  if (net_order_text) {
    if (strcmp(net_order_text, "fewest-terminals-first") == 0) {
      fewest_terminals_first = true;
    } else if (strcmp(net_order_text, "highest-fanout-first") == 0) {
      fewest_terminals_first = false;
    } else {
      fprintf(stderr, "ERROR: --net-order must be fewest-terminals-first or "
                      "highest-fanout-first.\n");
      return 64;
    }
  }
  if (!output_path || !grid_text || !width_text || !clearance_text ||
      !edge_text) {
    fprintf(stderr, "ERROR: route requires --out, --grid-nm, --trace-width-nm, "
                    "--clearance-nm and --edge-clearance-nm.\n");
    return 64;
  }
  char input_absolute[FS_PATH_MAX], output_absolute[FS_PATH_MAX];
  if (fs_path_absolute(input_absolute, sizeof(input_absolute), board_path) !=
          FS_OK ||
      fs_path_absolute(output_absolute, sizeof(output_absolute), output_path) !=
          FS_OK ||
      strcmp(input_absolute, output_absolute) == 0) {
    fprintf(stderr, "ERROR: route output must be a distinct path; source PCB "
                    "is never overwritten.\n");
    return 64;
  }
  RouterOptions route_options;
  memset(&route_options, 0, sizeof(route_options));
  route_options.layer = BOARD_LAYER_F_CU;
  route_options.max_cells = 1000000u;
  const char *cell_text = cli_option_value(argc, argv, "--max-cells");
  if (cell_text &&
      (!cli_parse_size_value(cell_text, &route_options.max_cells) ||
       route_options.max_cells < 16 || route_options.max_cells > 8000000))
    return 64;
  if ((layer_text && !two_layer &&
       board_layer_from_name(layer_text, &route_options.layer) != BOARD_OK) ||
      !board_layer_is_copper(route_options.layer) ||
      !cli_parse_positive_nm(grid_text, &route_options.grid_pitch_nm) ||
      !cli_parse_positive_nm(width_text, &route_options.trace_width_nm) ||
      !cli_parse_positive_nm(clearance_text, &route_options.clearance_nm) ||
      !cli_parse_positive_nm(edge_text, &route_options.edge_clearance_nm)) {
    fprintf(stderr, "ERROR: invalid route layer or dimensions; all dimensions "
                    "must be positive integer nanometres.\n");
    return 64;
  }

  Arena arena;
  arena_init(&arena, 131072u);
  Board board = {0};
  BoardDiag diag = {0};
  if (!cli_load_board(board_path, &arena, &board, &diag))
    return 2;
  if (diag.inexact_rotations || diag.unsupported_layers ||
      board.arc_track_count) {
    fprintf(
        stderr,
        "ERROR: route refused because copper geometry coverage is incomplete "
        "(inexact_rotations=%zu, unsupported_layers=%zu, arc_tracks=%zu).\n",
        diag.inexact_rotations, diag.unsupported_layers, board.arc_track_count);
    arena_destroy(&arena);
    return 3;
  }

  CopperConnectivityReport before = {0};
  CopperConnectivityStatus connectivity_status =
      copper_connectivity_analyze(&board, NULL, &arena, NULL, &before);
  if (connectivity_status != COPPER_CONNECTIVITY_OK) {
    fprintf(stderr, "ERROR: initial connectivity analysis failed (%d).\n",
            (int)connectivity_status);
    arena_destroy(&arena);
    return 3;
  }

  size_t connection_count = 0u;
  for (size_t ni = 0u; ni < board.net_count; ++ni) {
    const BoardNet *net = &board.nets[ni];
    if (net->id == 0u)
      continue;
    const CopperNetConnectivity *initial =
        cli_connectivity_net_by_id(&before, net->id);
    if (!initial || initial->pad_count < 2u || initial->status == REPORT_PASS)
      continue;
    if (initial->status != REPORT_FAIL) {
      fprintf(
          stderr,
          "ERROR: net '%s' is not safely routeable (status=%s, reason=%s).\n",
          net->name ? net->name : "(unnamed)",
          report_status_name(initial->status),
          initial->reason_code ? initial->reason_code : "UNKNOWN");
      arena_destroy(&arena);
      return 3;
    }
    ++connection_count;
  }

  CopperRouteConnection *connections =
      connection_count ? (CopperRouteConnection *)arena_alloc_array(
                             &arena, sizeof(*connections), connection_count)
                       : NULL;
  if (connection_count && !connections) {
    arena_destroy(&arena);
    return 2;
  }
  if (connections)
    memset(connections, 0, sizeof(*connections) * connection_count);

  size_t ci = 0u;
  for (size_t ni = 0u; ni < board.net_count; ++ni) {
    const BoardNet *net = &board.nets[ni];
    if (net->id == 0u)
      continue;
    const CopperNetConnectivity *initial =
        cli_connectivity_net_by_id(&before, net->id);
    if (!initial || initial->pad_count < 2u || initial->status == REPORT_PASS)
      continue;
    uint32_t *terminal_indices = (uint32_t *)arena_alloc_array(
        &arena, sizeof(*terminal_indices), initial->pad_count);
    if (!terminal_indices) {
      arena_destroy(&arena);
      return 2;
    }
    size_t terminal_count = 0u;
    for (size_t pi = 0u; pi < board.pad_count; ++pi) {
      const BoardPad *pad = &board.pads[pi];
      if (pad->net != net->id)
        continue;
      if ((pad->layers &
           (two_layer ? (BOARD_LAYER_BIT(BOARD_LAYER_B_CU + 1) - UINT64_C(1))
                      : BOARD_LAYER_BIT(route_options.layer))) == 0u) {
        fprintf(stderr,
                "ERROR: net '%s' has a pad not present on routing layer %s.\n",
                net->name ? net->name : "(unnamed)",
                board_layer_name(route_options.layer));
        arena_destroy(&arena);
        return 3;
      }
      if (terminal_count >= initial->pad_count) {
        fprintf(stderr, "ERROR: inconsistent pad count for net '%s'.\n",
                net->name ? net->name : "(unnamed)");
        arena_destroy(&arena);
        return 3;
      }
      terminal_indices[terminal_count++] = (uint32_t)pi;
    }
    if (terminal_count != initial->pad_count || terminal_count < 2u) {
      fprintf(stderr, "ERROR: inconsistent physical endpoints for net '%s'.\n",
              net->name ? net->name : "(unnamed)");
      arena_destroy(&arena);
      return 3;
    }
    connections[ci].net_id = net->id;
    connections[ci].terminal_pad_indices = terminal_indices;
    connections[ci].terminal_count = terminal_count;
    connections[ci].priority = cli_route_priority(
        &board, net->id, initial->pad_count, fewest_terminals_first);
    connections[ci].trace_width_nm = route_options.trace_width_nm;
    connections[ci].clearance_nm = route_options.clearance_nm;
    ++ci;
  }

  printf("ROUTE ORDER: %s\n", fewest_terminals_first ? "fewest-terminals-first"
                                                     : "highest-fanout-first");
  CopperRoutePlanOptions plan_options;
  memset(&plan_options, 0, sizeof(plan_options));
  plan_options.layer = route_options.layer;
  plan_options.grid_pitch_nm = route_options.grid_pitch_nm;
  plan_options.edge_clearance_nm = route_options.edge_clearance_nm;
  plan_options.max_cells_per_route = route_options.max_cells;
  plan_options.max_total_route_segments = 250000u;
  if (two_layer) {
    size_t budget = 5000000u;
    const char *budget_text = cli_option_value(argc, argv, "--max-expansions");
    if (budget_text &&
        (!cli_parse_size_value(budget_text, &budget) || !budget)) {
      arena_destroy(&arena);
      return 64;
    }
    plan_options.max_total_expanded_nodes = budget;
  }
  plan_options.continue_after_failure = allow_partial;
  plan_options.two_layer = two_layer;
  plan_options.via_size_nm = via_size;
  plan_options.via_drill_nm = via_drill;
  plan_options.via_cost = (uint64_t)via_cost;
  printf("ROUTE ENGINE: %s\n", two_layer
                                   ? "native weighted multilayer wavefront"
                                   : "legacy single-layer");
  CopperRoutePlanResult plan;
  RouterStatus plan_status;
  size_t route_passes = two_layer ? 4u : 1u;
  const char *passes_text = cli_option_value(argc, argv, "--route-passes");
  if (passes_text &&
      (!cli_parse_size_value(passes_text, &route_passes) || !route_passes ||
       route_passes > COPPER_ROUTE_MAX_TRIALS || !two_layer)) {
    arena_destroy(&arena);
    return 64;
  }
  if (two_layer && route_passes > 1) {
    CopperRouteSearchResult search;
    plan_status = copper_route_search(&board, connections, connection_count,
                                      &plan_options, route_passes, false, NULL,
                                      NULL, &arena, &search);
    plan = search.plan;
    for (size_t i = 0; i < search.trial_count; ++i) {
      const CopperRouteTrial *t = &search.trials[i];
      printf("ROUTE TRIAL %zu strategy=%u unresolved=%zu tracks=%zu vias=%zu "
             "expansions=%zu complete=%s\n",
             i, t->strategy, t->unresolved, t->tracks, t->vias, t->expansions,
             t->complete ? "yes" : "no");
    }
    if (search.selected != SIZE_MAX)
      printf("SELECTED TRIAL: %zu\n", search.selected);
    else {
      fprintf(stderr, "ERROR: no usable routing candidate.\n");
      arena_destroy(&arena);
      return 3;
    }
  } else
    plan_status = copper_route_plan(&board, connections, connection_count,
                                    &plan_options, &arena, &plan);

  for (size_t ni = 0u; ni < plan.net_count; ++ni) {
    const CopperRouteNetResult *net_result = &plan.nets[ni];
    const CopperRouteConnection *connection =
        &connections[net_result->source_connection_index];
    const BoardNet *net = board_net_by_id(&board, net_result->net_id);
    size_t segments = 0u;
    for (size_t bi = 0u; bi < net_result->branch_count; ++bi) {
      const CopperRouteBranchResult *branch =
          &plan.branches[net_result->first_branch + bi];
      if (branch->route.status == ROUTER_OK && branch->route.point_count >= 2u)
        segments += branch->route.point_count - 1u;
    }
    printf("ROUTE %-16s status=%s branches=%zu/%zu segments=%zu priority=%d\n",
           net && net->name ? net->name : "(unnamed)",
           net_result->status == ROUTER_OK               ? "PASS"
           : net_result->status == ROUTER_ERR_SKIPPED    ? "SKIPPED"
           : net_result->status == ROUTER_ERR_NO_PATH    ? "NO_PATH"
           : net_result->status == ROUTER_ERR_UNVERIFIED ? "UNVERIFIED"
           : net_result->status == ROUTER_ERR_LIMIT      ? "LIMIT"
                                                         : "FAIL",
           net_result->routed_terminal_count > 0u
               ? net_result->routed_terminal_count - 1u
               : 0u,
           net_result->branch_count, segments, connection->priority);
    for (size_t bi = 0u; bi < net_result->branch_count; ++bi) {
      const CopperRouteBranchResult *branch =
          &plan.branches[net_result->first_branch + bi];
      if (branch->route.status != ROUTER_OK)
        printf("  branch %u->%u: %s (%s)\n", branch->source_pad_index,
               branch->target_pad_index, branch->route.message,
               cli_router_status_label(branch->route.status));
    }
  }

  if (plan_status != ROUTER_OK && !allow_partial) {
    fprintf(
        stderr,
        "ERROR: routing incomplete (%zu failed nets); source PCB was not "
        "changed. Use --allow-partial to save a non-manufacturing preview.\n",
        plan.failed_net_count);
    arena_destroy(&arena);
    return 3;
  }
  if (plan_status != ROUTER_OK && plan_status != ROUTER_ERR_NO_PATH &&
      plan_status != ROUTER_ERR_LIMIT && plan_status != ROUTER_ERR_UNVERIFIED &&
      plan_status != ROUTER_ERR_GEOMETRY && plan_status != ROUTER_ERR_SKIPPED) {
    fprintf(stderr,
            "ERROR: router failed with non-recoverable status %s; no output "
            "written.\n",
            cli_router_status_label(plan_status));
    arena_destroy(&arena);
    return 2;
  }
  if (plan_status != ROUTER_OK && plan.generated_track_count == 0u) {
    fprintf(stderr,
            "ERROR: no successful tracks to preserve in a partial preview.\n");
    arena_destroy(&arena);
    return 3;
  }

  Board routed = board;
  if (plan.generated_track_count > 0u) {
    if (board.track_count > SIZE_MAX - plan.generated_track_count) {
      arena_destroy(&arena);
      return 2;
    }
    size_t total = board.track_count + plan.generated_track_count;
    BoardTrack *tracks =
        (BoardTrack *)arena_alloc_array(&arena, sizeof(*tracks), total);
    if (!tracks) {
      arena_destroy(&arena);
      return 2;
    }
    if (board.track_count)
      memcpy(tracks, board.tracks, board.track_count * sizeof(*tracks));
    memcpy(tracks + board.track_count, plan.generated_tracks,
           plan.generated_track_count * sizeof(*tracks));
    routed.tracks = tracks;
    routed.track_count = total;
  }
  if (plan.generated_via_count) {
    if (board.via_count > SIZE_MAX - plan.generated_via_count) {
      arena_destroy(&arena);
      return 2;
    }
    size_t total = board.via_count + plan.generated_via_count;
    BoardVia *vias = arena_alloc_array(&arena, sizeof(*vias), total);
    if (!vias) {
      arena_destroy(&arena);
      return 2;
    }
    if (board.via_count)
      memcpy(vias, board.vias, board.via_count * sizeof(*vias));
    memcpy(vias + board.via_count, plan.generated_vias,
           plan.generated_via_count * sizeof(*vias));
    routed.vias = vias;
    routed.via_count = total;
  }
  BoardDiag routed_diag = {0};
  if (board_validate(&routed, &routed_diag) != BOARD_OK) {
    fprintf(stderr, "ERROR: routed preview failed structural validation: %s.\n",
            routed_diag.message);
    arena_destroy(&arena);
    return 3;
  }
  CopperConnectivityReport routed_connectivity = {0};
  connectivity_status = copper_connectivity_analyze(&routed, NULL, &arena, NULL,
                                                    &routed_connectivity);
  if (connectivity_status != COPPER_CONNECTIVITY_OK) {
    fprintf(stderr, "ERROR: routed connectivity analysis failed (%d).\n",
            (int)connectivity_status);
    arena_destroy(&arena);
    return 3;
  }
  size_t disconnected = 0u;
  for (size_t ni = 0u; ni < routed_connectivity.count; ++ni) {
    const CopperNetConnectivity *net = &routed_connectivity.nets[ni];
    if (net->pad_count < 2u && net->orphan_conductor_components == 0u &&
        net->status != REPORT_INVALID_INPUT && net->status != REPORT_FAIL)
      continue;
    if (net->status != REPORT_PASS)
      ++disconnected;
  }
  if (disconnected != 0u && !allow_partial) {
    fprintf(stderr,
            "ERROR: connectivity remains incomplete (%zu nets); no output "
            "written.\n",
            disconnected);
    arena_destroy(&arena);
    return 3;
  }
  if (!cli_write_board_candidate(&routed, &arena, output_path)) {
    fprintf(stderr, "ERROR: could not write routed board '%s'.\n", output_path);
    arena_destroy(&arena);
    return 2;
  }

  Arena verify_arena;
  arena_init(&verify_arena, 65536u);
  Board verified = {0};
  BoardDiag verify_diag = {0};
  BoardStatus load_status =
      board_load_kicad(output_path, &verify_arena, &verified, &verify_diag);
  /* Initialize before the conditional analysis call. MSVC /W4 /WX
   * cannot prove that the analyzer populates every field on success. */
  CopperConnectivityReport verified_connectivity = {0};
  CopperConnectivityStatus verify_status =
      load_status == BOARD_OK
          ? copper_connectivity_analyze(&verified, NULL, &verify_arena, NULL,
                                        &verified_connectivity)
          : COPPER_CONNECTIVITY_ERR_ARGUMENT;
  if (load_status != BOARD_OK || verify_status != COPPER_CONNECTIVITY_OK ||
      verified.via_count != routed.via_count ||
      verified.track_count != routed.track_count) {
    fprintf(stderr, "ERROR: routed output could not be reloaded and "
                    "connectivity-checked.\n");
    arena_destroy(&verify_arena);
    arena_destroy(&arena);
    return 3;
  }
  size_t verified_connected = 0u, verified_disconnected = 0u;
  for (size_t ni = 0u; ni < verified_connectivity.count; ++ni) {
    const CopperNetConnectivity *net = &verified_connectivity.nets[ni];
    if (net->pad_count < 2u && net->orphan_conductor_components == 0u &&
        net->status != REPORT_INVALID_INPUT && net->status != REPORT_FAIL)
      continue;
    if (net->status == REPORT_PASS)
      ++verified_connected;
    else
      ++verified_disconnected;
  }
  if (verified_disconnected != 0u && !allow_partial) {
    fprintf(
        stderr,
        "ERROR: reload found disconnected nets; no complete route claimed.\n");
    arena_destroy(&verify_arena);
    arena_destroy(&arena);
    return 3;
  }
  printf("ROUTED OUTPUT: %s\n", output_path);
  printf("RESULT: %s | nets connected=%zu disconnected=%zu | added tracks=%zu "
         "vias=%zu\n",
         plan.complete && verified_disconnected == 0u ? "COMPLETE" : "PARTIAL",
         verified_connected, verified_disconnected, plan.generated_track_count,
         plan.generated_via_count);
  if (verified_disconnected != 0u)
    puts("WARNING: partial routing preview only. Do not commit or fabricate.");
  arena_destroy(&verify_arena);
  arena_destroy(&arena);
  return plan.complete && verified_disconnected == 0u ? 0 : 3;
}

static int command_assets_context(int argc, char **argv) {
  const char *prompt_path = cli_option_value(argc, argv, "--prompt-file");
  const char *symbols_root = cli_option_value(argc, argv, "--symbols-root");
  const char *footprints_root =
      cli_option_value(argc, argv, "--footprints-root");
  const char *output_path = cli_option_value(argc, argv, "--out");
  if (!prompt_path || !symbols_root || !footprints_root || !output_path) {
    fprintf(stderr, "ERROR: assets context requires --prompt-file, "
                    "--symbols-root, --footprints-root and --out\n");
    return 64;
  }
  Arena arena;
  arena_init(&arena, 128u * 1024u);
  CopperKicadAssetContextResult result;
  CopperKicadCompileStatus status = copper_kicad_asset_context_write(
      &arena, prompt_path, symbols_root, footprints_root, output_path, &result);
  if (status != COPPER_KICAD_COMPILE_OK) {
    fprintf(stderr, "ERROR: KiCad asset context: %s\n",
            copper_kicad_compile_status_name(status));
    arena_destroy(&arena);
    return 2;
  }
  printf("KiCad asset context written: %s\n", result.output_path);
  printf("Symbols: %zu (%zu pins); footprints: %zu (%zu pads)\n",
         result.symbol_count, result.symbol_pin_count, result.footprint_count,
         result.footprint_pad_count);
  arena_destroy(&arena);
  return 0;
}

static int command_assets_map_catalogue(int argc, char **argv) {
  const char *catalogue = argc >= 4 ? argv[3] : NULL;
  const char *symbols_root = cli_option_value(argc, argv, "--symbols-root");
  const char *footprints_root = cli_option_value(argc, argv, "--footprints-root");
  const char *output_path = cli_option_value(argc, argv, "--out");
  if (!catalogue || !symbols_root || !footprints_root || !output_path) {
    fprintf(stderr, "ERROR: assets map-catalogue requires FILE.json, --symbols-root, --footprints-root and --out\n");
    return 64;
  }
  KicadCatalogueExtractSummary summary = {0};
  KicadAssetError error = {0};
  KicadAssetStatus status = kicad_catalogue_extract_write(
      catalogue, symbols_root, footprints_root, output_path, &summary, &error);
  if (status != KICAD_ASSET_OK) {
    fprintf(stderr, "ERROR: KiCad catalogue extraction failed: %s: %s\n",
            kicad_asset_status_name(status),
            error.message ? error.message : "no diagnostic");
    return 2;
  }
  puts("COPPER KICAD CATALOGUE EXTRACTION");
  printf("Parts                    : %zu\n", summary.part_count);
  printf("Symbols resolved         : %zu\n", summary.symbol_resolved_count);
  printf("Footprints resolved      : %zu\n", summary.footprint_resolved_count);
  printf("Exact number-map candidates: %zu (inferred/unverified)\n", summary.exact_mapping_candidate_count);
  printf("Explicit mappings valid  : %zu\n", summary.explicit_mapping_valid_count);
  printf("Ambiguous/incomplete     : %zu\n", summary.ambiguous_or_incomplete_count);
  printf("Missing assets           : %zu\n", summary.missing_asset_count);
  printf("Evidence report          : %s\n", output_path);
  puts("KiCad library evidence supplies symbol pin electrical types and footprint pad geometry; it does not supply manufacturer ratings or prove the pin-to-pad relation. Inferred maps remain unverified.");
  return 0;
}

static int command_design_compile(int argc, char **argv) {
  const char *intent_path = cli_option_value(argc, argv, "--intent");
  const char *output_parent = cli_option_value(argc, argv, "--out");
  const char *symbols_root = cli_option_value(argc, argv, "--symbols-root");
  const char *footprints_root =
      cli_option_value(argc, argv, "--footprints-root");
  const char *max_arg = cli_option_value(argc, argv, "--max-components");
  if (!intent_path || !output_parent || !symbols_root || !footprints_root) {
    fprintf(stderr, "ERROR: design compile requires --intent, --out, "
                    "--symbols-root and --footprints-root\n");
    return 64;
  }
  CopperKicadCompileOptions options;
  memset(&options, 0, sizeof(options));
  options.intent_path = intent_path;
  options.output_parent = output_parent;
  options.symbol_root = symbols_root;
  options.footprint_root = footprints_root;
  if (max_arg) {
    char *end = NULL;
    unsigned long parsed = strtoul(max_arg, &end, 10);
    if (!end || *end || parsed == 0ul || parsed > UINT32_MAX) {
      fprintf(stderr, "ERROR: --max-components must be an integer in [1, %u]\n",
              UINT32_MAX);
      return 64;
    }
    options.maximum_components = (uint32_t)parsed;
  }
  Arena arena;
  arena_init(&arena, 256u * 1024u);
  CopperKicadCompileResult result;
  CopperKicadCompileStatus status =
      copper_kicad_design_compile(&arena, &options, &result);
  if (status != COPPER_KICAD_COMPILE_OK) {
    fprintf(stderr, "ERROR: design compile: %s: %s\n",
            copper_kicad_compile_status_name(status),
            result.message ? result.message : "no diagnostic");
    arena_destroy(&arena);
    return 2;
  }
  puts("COPPER NATIVE KICAD COMPILER");
  printf("Project: %s\n", result.project_directory);
  printf("Schematic: %s\n", result.schematic_path);
  printf("PCB: %s\n", result.board_path);
  printf("Components: %zu; pads: %zu; nets: %zu; no-connects: %zu\n",
         result.component_count, result.pad_count, result.net_count,
         result.no_connect_count);
  printf("Intent SHA-256: %s\n", result.intent_hash_sha256);
  printf("Design SHA-256: %s\n", result.design_hash_sha256);
  printf("Routing generated: %s\n", result.routing_generated ? "yes" : "no");
  printf("Status: %s\n", result.message ? result.message : "generated");
  arena_destroy(&arena);
  return 0;
}

static bool cli_has_flag(int argc, char **argv, const char *name) {
  for (int i = 0; i < argc; ++i)
    if (strcmp(argv[i], name) == 0)
      return true;
  return false;
}

static bool cli_parse_positive_nm(const char *text, G2Nm *out) {
  if (!text || !out || !text[0])
    return false;
  char *end = NULL;
  errno = 0;
  long long value = strtoll(text, &end, 10);
  if (errno == ERANGE || !end || end == text || *end != '\0' || value <= 0)
    return false;
  *out = (G2Nm)value;
  return true;
}

static bool cli_parse_i32(const char *text, int32_t *out) {
  if (text == NULL || out == NULL || text[0] == '\0')
    return false;
  char *end = NULL;
  errno = 0;
  long value = strtol(text, &end, 10);
  if (errno == ERANGE || end == text || *end != '\0' || value < INT32_MIN ||
      value > INT32_MAX)
    return false;
  *out = (int32_t)value;
  return true;
}

static void current_date_utc(char out[11]) {
  time_t now = time(NULL);
#ifdef _WIN32
  struct tm utc_value;
  struct tm *utc = gmtime_s(&utc_value, &now) == 0 ? &utc_value : NULL;
#else
  struct tm *utc = gmtime(&now);
#endif
  if (!utc || strftime(out, 11, "%Y-%m-%d", utc) != 10) {
    memcpy(out, "1970-01-01", 11);
  }
}

static bool cli_load_board(const char *path, Arena *arena, Board *board,
                           BoardDiag *diag) {
  arena_init(arena, 65536);
  BoardStatus st = board_load_kicad(path, arena, board, diag);
  if (st != BOARD_OK) {
    fprintf(stderr, "ERROR: board load failed: %s (%s)\n",
            diag && diag->message[0] ? diag->message : "no diagnostic", path);
    arena_destroy(arena);
    return false;
  }
  st = board_validate(board, diag);
  if (st != BOARD_OK) {
    fprintf(stderr, "ERROR: board validation failed: %s\n",
            diag && diag->message[0] ? diag->message : "invalid model");
    arena_destroy(arena);
    return false;
  }
  return true;
}

static void print_board_summary(const Board *b, const BoardDiag *d) {
  printf("KiCad board version: %u\n", b->kicad_file_version);
  printf("Copper layers: %u  Total layer records: %zu\n",
         b->rules.copper_layers, b->layer_count);
  printf("Nets: %zu  Footprints: %zu  Pads: %zu\n", b->net_count,
         b->footprint_count, b->pad_count);
  printf("Tracks: %zu  Arc tracks: %zu  Vias: %zu  Zones: %zu\n",
         b->track_count, b->arc_track_count, b->via_count, b->zone_count);
  printf("Edge.Cuts primitives: %zu  Board thickness: ", b->edge_count);
  if (b->rules.board_thickness == BOARD_UNSET_NM)
    puts("not specified");
  else
    printf("%.6f mm\n", (double)b->rules.board_thickness / 1000000.0);
  printf("Importer coverage: skipped records=%zu, unmodelled geometry=%zu, "
         "inexact pad rotations=%zu, unsupported layers=%zu\n",
         d->unmodelled_records, d->unmodelled_geometry_records,
         d->inexact_rotations, d->unsupported_layers);
  if (d->first_unmodelled[0])
    printf("First unmodelled record: %s\n", d->first_unmodelled);
  puts(
      "Raw KiCad syntax tree: retained in arena for loss-preserving consumers");
}

static int command_user_board_inspect(const char *path) {
  Arena arena;
  Board b = {0};
  BoardDiag diag = {0};
  if (!cli_load_board(path, &arena, &b, &diag))
    return 1;
  print_board_summary(&b, &diag);
  arena_destroy(&arena);
  return 0;
}

static int command_dev_board_validate(const char *path) {
  Arena arena;
  Board b = {0};
  BoardDiag diag = {0};
  if (!cli_load_board(path, &arena, &b, &diag))
    return 1;
  printf("PASS: board model references and geometry are structurally valid\n");
  print_board_summary(&b, &diag);
  arena_destroy(&arena);
  return 0;
}

static const char *jlc_class_name(JlcClass c) {
  switch (c) {
  case JLC_CLASS_BASIC:
    return "BASIC";
  case JLC_CLASS_PREFERRED:
    return "PREFERRED";
  case JLC_CLASS_EXTENDED:
    return "EXTENDED";
  default:
    return "UNKNOWN";
  }
}

static int command_user_parts_used(int argc, char **argv) {
  const char *board_path = argv[3];
  const char *catalogue_path = cli_option_value(argc, argv, "--catalogue");
  const char *jlc_path = cli_option_value(argc, argv, "--jlc-catalogue");
  uint32_t max_age = 0;
  const char *age_arg = cli_option_value(argc, argv, "--jlc-max-age-days");
  char age_env[64];
  if (!age_arg && cli_copy_environment_value("COPPER_JLC_MAX_AGE_DAYS", age_env,
                                             sizeof(age_env)))
    age_arg = age_env;
  if (age_arg) {
    char *end = NULL;
    unsigned long value = strtoul(age_arg, &end, 10);
    if (!end || *end || value > UINT32_MAX) {
      fprintf(stderr, "ERROR: JLC maximum age must be an unsigned integer\n");
      return 64;
    }
    max_age = (uint32_t)value;
  }
  if (jlc_path && !age_arg) {
    fprintf(stderr, "ERROR: select catalogue freshness explicitly with "
                    "--jlc-max-age-days N or COPPER_JLC_MAX_AGE_DAYS\n");
    return 64;
  }
  Arena arena;
  Board b = {0};
  BoardDiag diag = {0};
  if (!cli_load_board(board_path, &arena, &b, &diag))
    return 1;
  PartCatalogue catalogue = {0};
  bool have_catalogue = false;
  if (catalogue_path) {
    PartCatalogueError error;
    PartCatalogueStatus st =
        part_catalogue_parse_file(&arena, catalogue_path, &catalogue, &error);
    if (st != PART_CATALOGUE_OK) {
      fprintf(stderr, "ERROR: cannot load parts catalogue %s: %s\n",
              catalogue_path, part_catalogue_status_name(st));
      arena_destroy(&arena);
      return 1;
    }
    have_catalogue = true;
  }
  JlcCatalogue jlc;
  bool have_jlc = false;
  if (jlc_path) {
    char today[11];
    current_date_utc(today);
    JlcCatalogueStatus st =
        jlc_catalogue_load(jlc_path, &arena, today, max_age, &jlc);
    if (st != JLC_CATALOGUE_OK) {
      fprintf(stderr, "ERROR: cannot load JLC catalogue %s: %s\n", jlc_path,
              jlc_catalogue_status_name(st));
      arena_destroy(&arena);
      return 1;
    }
    have_jlc = true;
  }
  puts(
      "REFERENCE  VALUE        FOOTPRINT                         PART ID / MPN "
      "                        LCSC ID   CLASS      STOCK       UNIT PRICE");
  for (size_t i = 0; i < b.footprint_count; ++i) {
    const BoardFootprint *fp = &b.footprints[i];
    const PartRecord *match = NULL;
    size_t matches = 0;
    if (have_catalogue) {
      if (fp->part_id) {
        match = part_catalogue_find(&catalogue, fp->part_id);
        matches = match ? 1u : 0u;
      } else if (fp->mpn) {
        for (size_t p = 0; p < catalogue.part_count; ++p) {
          const PartRecord *candidate = &catalogue.parts[p];
          if (candidate->mpn && strcmp(candidate->mpn, fp->mpn) == 0 &&
              (!fp->manufacturer || !candidate->manufacturer ||
               strcmp(candidate->manufacturer, fp->manufacturer) == 0)) {
            match = candidate;
            ++matches;
          }
        }
      } else if (fp->lib_id) {
        for (size_t p = 0; p < catalogue.part_count; ++p) {
          const PartRecord *candidate = &catalogue.parts[p];
          if (candidate->footprint_id &&
              strcmp(candidate->footprint_id, fp->lib_id) == 0) {
            match = candidate;
            ++matches;
          }
        }
      }
    }
    const JlcPart *jp = NULL;
    if (have_jlc) {
      if (fp->lcsc_id)
        jp = jlc_catalogue_find_lcsc_id(&jlc, fp->lcsc_id);
      if (!jp && fp->part_id)
        jp = jlc_catalogue_find_part_id(&jlc, fp->part_id);
      if (!jp && matches == 1 && match)
        jp = jlc_catalogue_find_part_id(&jlc, match->id);
    }
    const char *part_label = matches == 1 && match
                                 ? match->id
                                 : (fp->mpn ? fp->mpn : "(not resolved)");
    printf("%-10s %-12s %-32s %-36s ", fp->reference ? fp->reference : "?",
           fp->value ? fp->value : "?", fp->lib_id ? fp->lib_id : "(unknown)",
           part_label);
    if (jp) {
      printf("%-9s %-10s ", jp->lcsc_id, jlc_class_name(jp->part_class));
      if (jp->has_stock)
        printf("%-11u ", jp->stock);
      else
        printf("%-11s ", "not listed");
      if (jp->has_price)
        printf("$%lld.%06lld", (long long)(jp->unit_price_micro_usd / 1000000),
               (long long)(jp->unit_price_micro_usd % 1000000));
      else
        printf("not listed");
      if (jp->observed_date)
        printf("  as-of %s", jp->observed_date);
      putchar('\n');
    } else {
      printf(
          "%-9s %-10s %-11s %s\n", "-", "-", "-",
          !have_catalogue ? (have_jlc ? "no board identity to join"
                                      : "catalogue not supplied")
          : matches > 1
              ? "AMBIGUOUS footprint mapping; add exact Copper Part ID property"
          : matches == 1
              ? (have_jlc ? "no LCSC mapping in JLC catalogue"
                          : "part resolved; no JLC catalogue supplied")
              : "NO exact part identity; footprint alone is not an orderable "
                "MPN");
    }
  }
  if (b.footprint_count == 0)
    puts("No footprints found.");
  arena_destroy(&arena);
  return 0;
}

static int run_dfm_command(const char *board_path, const char *rules_path,
                           uint32_t copper_oz_x10, const char *edge_type,
                           const char *mask_color, char **out_text,
                           size_t *out_length, ReportStatus *out_verdict,
                           FabRuleSet *out_rules, CopperReport *out_report,
                           Board *out_board, BoardDiag *out_diag,
                           Arena *arena) {
  if (!board_path || !rules_path || !arena || !out_text || !out_length ||
      !out_verdict || !out_rules || !out_report || !out_board || !out_diag)
    return 1;
  if (!cli_load_board(board_path, arena, out_board, out_diag))
    return 1;
  char today[11];
  current_date_utc(today);
  FabStatus fs = fab_rules_load(rules_path, arena, today, 90, out_rules);
  if (fs != FAB_OK) {
    fprintf(stderr, "ERROR: fabrication rules rejected: %s\n",
            fab_status_name(fs));
    arena_destroy(arena);
    return 1;
  }
  size_t total_objects = out_board->track_count + out_board->arc_track_count +
                         out_board->via_count + out_board->pad_count +
                         out_board->footprint_count;
  size_t cap = 512u + out_rules->rule_count * 8u + total_objects * 4u;
  if (cap < 512u || cap > 262144u)
    cap = 262144u;
  CopperReport report;
  report_init(&report, arena, cap);
  if (!report.findings) {
    fprintf(stderr, "ERROR: report allocation failed\n");
    arena_destroy(arena);
    return 1;
  }
  DfmOptions options = {copper_oz_x10, edge_type, false, mask_color};
  DfmStatus ds =
      dfm_check_board(out_board, out_diag, out_rules, &options, arena, &report);
  if (ds != DFM_OK) {
    fprintf(stderr, "ERROR: DFM execution failed: %d\n", (int)ds);
    arena_destroy(arena);
    return 1;
  }
  size_t text_cap = 4u * 1024u * 1024u;
  char *text = (char *)arena_alloc(arena, text_cap);
  if (!text) {
    fprintf(stderr, "ERROR: report text allocation failed\n");
    arena_destroy(arena);
    return 1;
  }
  size_t n = report_format_text(&report, board_path, text, text_cap);
  if (n >= text_cap) {
    fprintf(stderr, "ERROR: report text exceeded configured size limit\n");
    arena_destroy(arena);
    return 1;
  }
  *out_text = text;
  *out_length = n;
  *out_verdict = report_overall(&report);
  *out_report = report;
  return 0;
}

static bool cli_open_project_state(const char *project_dir, Arena *arena,
                                   CopperProject *project,
                                   CopperDesignState *state, bool create_state);

static CopperDesignStateStatus cli_register_state_file(
    CopperDesignState *state, const char *key, CopperArtifactType type,
    const char *path, CopperArtifactStatus artifact_status,
    const char *const *dependencies, size_t dependency_count,
    CopperDesignStateError *error) {
  char absolute[FS_PATH_MAX];
  CopperArtifactSpec spec;
  if (state == NULL || key == NULL || path == NULL ||
      fs_path_absolute(absolute, sizeof(absolute), path) != FS_OK ||
      !fs_file_exists(absolute)) {
    if (error != NULL) {
      error->status = COPPER_DESIGN_STATE_ERR_NOT_FOUND;
      (void)snprintf(
          error->message, sizeof(error->message),
          "Tracked artifact path is missing or cannot be resolved: %s",
          path != NULL ? path : "(null)");
    }
    return COPPER_DESIGN_STATE_ERR_NOT_FOUND;
  }
  memset(&spec, 0, sizeof(spec));
  spec.key = key;
  spec.type = type;
  spec.path = absolute;
  spec.status = artifact_status;
  spec.dependencies = dependencies;
  spec.dependency_count = dependency_count;
  return copper_design_state_register_artifact(state, &spec, error);
}

/* First-pass, per-segment physics report. This deliberately records the
 * checkpoint as UNVERIFIED: the current extractor does not yet build the
 * connected conductor graph or calculate current distribution/post-layout
 * MNA. A user-supplied thickness is a uniform assumption across all copper
 * layers, explicitly printed in the report. */
static int command_user_physics_board(int argc, char **argv) {
  const char *board_path = argv[4];
  const char *thickness_arg =
      cli_option_value(argc, argv, "--copper-thickness-nm");
  const char *temperature_arg =
      cli_option_value(argc, argv, "--temperature-milli-c");
  const char *requested_report = cli_option_value(argc, argv, "--report");
  const char *project_dir = cli_option_value(argc, argv, "--project");
  G2Nm uniform_thickness_nm = 0;
  int32_t temperature_milli_c = 20000;
  if (thickness_arg &&
      !cli_parse_positive_nm(thickness_arg, &uniform_thickness_nm)) {
    fprintf(stderr,
            "ERROR: --copper-thickness-nm must be a positive integer in nm\n");
    return 64;
  }
  if (temperature_arg &&
      !cli_parse_i32(temperature_arg, &temperature_milli_c)) {
    fprintf(stderr,
            "ERROR: --temperature-milli-c must be a signed 32-bit integer\n");
    return 64;
  }

  Arena board_arena;
  Board board = {0};
  BoardDiag board_diag = {0};
  if (!cli_load_board(board_path, &board_arena, &board, &board_diag))
    return 1;

  CopperPcbPhysicsConfig config;
  copper_pcb_physics_config_init(&config);
  config.temperature_milli_c = temperature_milli_c;
  if (uniform_thickness_nm > 0) {
    for (size_t i = 0; i < board.layer_count; ++i) {
      const BoardLayer layer = board.layers[i].id;
      if (board_layer_is_copper(layer) && (unsigned)layer < BOARD_LAYER_COUNT)
        config.copper_thickness_nm_by_layer[layer] = uniform_thickness_nm;
    }
  }

  CopperPcbPhysicsReport physics;
  CopperPcbPhysicsStatus physics_status =
      copper_pcb_physics_analyze_board_tracks(&board, &board_arena, &config,
                                              &physics);
  if (physics_status != COPPER_PCB_PHYSICS_OK) {
    fprintf(stderr, "ERROR: PCB physics analysis failed: %s\n",
            copper_pcb_physics_status_name(physics_status));
    arena_destroy(&board_arena);
    return 1;
  }

  char count_probe[1];
  const size_t report_length = copper_pcb_physics_format_text(
      &physics, board_path, count_probe, sizeof(count_probe));
  if (report_length == SIZE_MAX) {
    fprintf(stderr, "ERROR: PCB physics report size overflow\n");
    arena_destroy(&board_arena);
    return 1;
  }
  char *report_text = (char *)arena_alloc(&board_arena, report_length + 1u);
  if (report_text == NULL ||
      copper_pcb_physics_format_text(&physics, board_path, report_text,
                                     report_length + 1u) != report_length) {
    fprintf(stderr, "ERROR: could not format PCB physics report\n");
    arena_destroy(&board_arena);
    return 1;
  }

  Arena state_arena;
  CopperProject project = {0};
  CopperDesignState state = {0};
  bool state_open = false;
  bool created_candidate = false;
  uint64_t candidate_revision = 0u;
  char default_report_path[FS_PATH_MAX];
  char absolute_board[FS_PATH_MAX];
  char absolute_report[FS_PATH_MAX];
  const char *report_path = requested_report;

  if (project_dir != NULL) {
    arena_init(&state_arena, 65536u);
    if (!cli_open_project_state(project_dir, &state_arena, &project, &state,
                                true)) {
      arena_destroy(&state_arena);
      arena_destroy(&board_arena);
      return 1;
    }
    state_open = true;
    if (!copper_design_state_has_candidate(&state)) {
      CopperDesignStateError state_error;
      CopperDesignStateStatus status = copper_design_state_create_candidate(
          &state, &candidate_revision, &state_error);
      if (status != COPPER_DESIGN_STATE_OK) {
        fprintf(stderr,
                "ERROR: PCB physics ran but candidate creation failed: %s\n",
                state_error.message);
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
        arena_destroy(&board_arena);
        return 1;
      }
      created_candidate = true;
    } else {
      candidate_revision = copper_design_state_candidate_revision(&state);
    }
    if (report_path == NULL) {
      char filename[96];
      (void)snprintf(filename, sizeof(filename), "pcb_physics_R%06llu.txt",
                     (unsigned long long)candidate_revision);
      if (fs_path_join(default_report_path, sizeof(default_report_path),
                       project.reports_dir, filename) != FS_OK) {
        fprintf(stderr,
                "ERROR: PCB physics report path exceeds filesystem limit\n");
        if (created_candidate)
          (void)copper_design_state_reject_candidate(&state, NULL);
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
        arena_destroy(&board_arena);
        return 1;
      }
      report_path = default_report_path;
    }
  }

  if (report_path != NULL) {
    FsStatus write_status =
        state_open
            ? fs_write_file_atomic_replace(report_path, report_text,
                                           report_length)
            : fs_write_file_exclusive(report_path, report_text, report_length);
    if (write_status != FS_OK) {
      fprintf(stderr, "ERROR: PCB physics report write failed: %s\n",
              fs_status_name(write_status));
      if (state_open) {
        if (created_candidate)
          (void)copper_design_state_reject_candidate(&state, NULL);
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
      }
      arena_destroy(&board_arena);
      return 1;
    }
    printf("Wrote PCB physics report: %s\n", report_path);
  } else {
    (void)fwrite(report_text, 1u, report_length, stdout);
  }

  if (state_open) {
    CopperDesignStateError state_error;
    CopperDesignStateStatus state_status = COPPER_DESIGN_STATE_OK;
    if (fs_path_absolute(absolute_board, sizeof(absolute_board), board_path) !=
            FS_OK ||
        fs_path_absolute(absolute_report, sizeof(absolute_report),
                         report_path) != FS_OK) {
      state_status = COPPER_DESIGN_STATE_ERR_RANGE;
      (void)snprintf(state_error.message, sizeof(state_error.message),
                     "Could not resolve PCB physics input/report paths.");
    }
    if (state_status == COPPER_DESIGN_STATE_OK)
      state_status = cli_register_state_file(
          &state, "input.board", COPPER_ARTIFACT_PCB, absolute_board,
          COPPER_ARTIFACT_PASS, NULL, 0u, &state_error);
    if (state_status == COPPER_DESIGN_STATE_OK) {
      const char *dependencies[] = {"input.board"};
      state_status = cli_register_state_file(
          &state, "result.physics_report", COPPER_ARTIFACT_PHYSICS_RESULT,
          absolute_report, COPPER_ARTIFACT_UNVERIFIED, dependencies, 1u,
          &state_error);
    }
    if (state_status == COPPER_DESIGN_STATE_OK) {
      CopperPipelineStageSpec stage;
      const char *inputs[] = {"input.board", "result.physics_report"};
      memset(&stage, 0, sizeof(stage));
      stage.stage = COPPER_STAGE_INITIAL_PHYSICS;
      stage.status = COPPER_PIPELINE_UNVERIFIED;
      stage.summary = "Straight-track resistance intervals recorded. Full "
                      "conductor graph, current distribution, via/pad/zone "
                      "modelling and post-layout MNA remain unverified.";
      stage.input_artifact_keys = inputs;
      stage.input_artifact_count = 2u;
      state_status =
          copper_design_state_set_pipeline_stage(&state, &stage, &state_error);
    }
    if (state_status == COPPER_DESIGN_STATE_OK) {
      char message[512];
      CopperEvidenceSpec evidence;
      memset(&evidence, 0, sizeof(evidence));
      (void)snprintf(
          message, sizeof(message),
          "Per-segment straight-track resistance intervals: analyzed=%zu; "
          "invalid_or_unverified=%zu; arcs=%zu; vias=%zu; zones=%zu. No branch "
          "currents or net-equivalent resistance are inferred.",
          physics.analyzed_track_count, physics.invalid_track_count,
          physics.arc_track_count_unmodeled, physics.via_count_unmodeled,
          physics.zone_count_unmodeled);
      evidence.key = "pcb.physics.straight_track_coverage";
      evidence.category = COPPER_EVIDENCE_PHYSICS;
      evidence.severity = COPPER_EVIDENCE_WARNING;
      evidence.verdict = COPPER_EVIDENCE_VERDICT_UNVERIFIED;
      evidence.subject = "board";
      evidence.metric = "analyzed_straight_track_count";
      evidence.message = message;
      evidence.unit = "segments";
      evidence.source_artifact_key = "result.physics_report";
      evidence.has_actual = true;
      evidence.actual = (double)physics.analyzed_track_count;
      state_status =
          copper_design_state_record_evidence(&state, &evidence, &state_error);
    }
    if (state_status == COPPER_DESIGN_STATE_OK) {
      char event_message[256];
      CopperDesignEventSpec event;
      memset(&event, 0, sizeof(event));
      (void)snprintf(
          event_message, sizeof(event_message),
          "Straight-track resistance analysis recorded: %zu analyzed, %zu "
          "invalid/unverified. Board-level physics remains UNVERIFIED.",
          physics.analyzed_track_count, physics.invalid_track_count);
      event.action = "physics.initial_analysed";
      event.actor = "copper";
      event.target = "pcb";
      event.message = event_message;
      state_status =
          copper_design_state_record_event(&state, &event, &state_error);
    }
    if (state_status != COPPER_DESIGN_STATE_OK) {
      fprintf(stderr,
              "ERROR: physics report written but Design State registration "
              "failed: %s\n",
              state_error.message);
      if (created_candidate)
        (void)copper_design_state_reject_candidate(&state, NULL);
      copper_design_state_close(&state);
      arena_destroy(&state_arena);
      arena_destroy(&board_arena);
      return 1;
    }
    printf("Design State candidate: R%06llu (physics checkpoint UNVERIFIED)\n",
           (unsigned long long)candidate_revision);
    copper_design_state_close(&state);
    arena_destroy(&state_arena);
  }

  printf("PCB physics: %zu/%zu straight tracks analyzed; coverage=%s\n",
         physics.analyzed_track_count, physics.track_count,
         copper_pcb_physics_coverage_name(physics.coverage));
  arena_destroy(&board_arena);
  return 0;
}

static CopperEvidenceVerdict cli_dfm_evidence_verdict(ReportStatus status) {
  if (status == REPORT_PASS)
    return COPPER_EVIDENCE_VERDICT_PASS;
  if (status == REPORT_FAIL)
    return COPPER_EVIDENCE_VERDICT_FAIL;
  return COPPER_EVIDENCE_VERDICT_UNVERIFIED;
}

static CopperDesignStateStatus
cli_record_dfm_evidence(CopperDesignState *state, const CopperReport *report,
                        ReportStatus verdict, CopperDesignStateError *error) {
  CopperEvidenceSpec evidence;
  char key[64];
  char message[768];
  for (size_t i = 0; i < report->count; ++i) {
    const ReportFinding *finding = &report->findings[i];
    CopperEvidenceVerdict item_verdict =
        cli_dfm_evidence_verdict(finding->status);
    CopperEvidenceSeverity severity = COPPER_EVIDENCE_INFO;
    if (item_verdict == COPPER_EVIDENCE_VERDICT_FAIL)
      severity = COPPER_EVIDENCE_ERROR;
    else if (item_verdict == COPPER_EVIDENCE_VERDICT_UNVERIFIED)
      severity = COPPER_EVIDENCE_WARNING;
    (void)snprintf(key, sizeof(key), "dfm.finding.%06zu", i);
    if (finding->has_measurement) {
      (void)snprintf(message, sizeof(message),
                     "rule=%s; kind=%s; object=%s; limit_nm=%lld; "
                     "measured_nm=%lld; detail=%s",
                     finding->rule_id ? finding->rule_id : "(none)",
                     finding->kind ? finding->kind : "(none)",
                     finding->object ? finding->object : "(none)",
                     (long long)finding->limit_nm,
                     (long long)finding->measured_nm,
                     finding->detail ? finding->detail : "(none)");
    } else {
      (void)snprintf(message, sizeof(message),
                     "rule=%s; kind=%s; object=%s; limit_nm=%lld; "
                     "measured_nm=UNAVAILABLE; detail=%s",
                     finding->rule_id ? finding->rule_id : "(none)",
                     finding->kind ? finding->kind : "(none)",
                     finding->object ? finding->object : "(none)",
                     (long long)finding->limit_nm,
                     finding->detail ? finding->detail : "(none)");
    }
    memset(&evidence, 0, sizeof(evidence));
    evidence.key = key;
    evidence.category = COPPER_EVIDENCE_DFM;
    evidence.severity = severity;
    evidence.verdict = item_verdict;
    evidence.subject = finding->object ? finding->object : "board";
    evidence.metric = finding->kind
                          ? finding->kind
                          : (finding->rule_id ? finding->rule_id : "dfm_rule");
    evidence.message = message;
    evidence.unit = finding->has_measurement ? "nm" : NULL;
    evidence.source_artifact_key = "result.dfm_report";
    evidence.has_actual = finding->has_measurement;
    evidence.actual = (double)finding->measured_nm;
    CopperDesignStateStatus ds =
        copper_design_state_record_evidence(state, &evidence, error);
    if (ds != COPPER_DESIGN_STATE_OK)
      return ds;
  }

  memset(&evidence, 0, sizeof(evidence));
  evidence.key = "dfm.overall";
  evidence.category = COPPER_EVIDENCE_DFM;
  evidence.severity = verdict == REPORT_FAIL         ? COPPER_EVIDENCE_ERROR
                      : verdict == REPORT_UNVERIFIED ? COPPER_EVIDENCE_WARNING
                                                     : COPPER_EVIDENCE_INFO;
  evidence.verdict = cli_dfm_evidence_verdict(verdict);
  evidence.subject = "board";
  evidence.metric = "dfm_overall";
  (void)snprintf(
      message, sizeof(message),
      "DFM verdict=%s; findings=%zu; pass=%zu; fail=%zu; unverified=%zu. "
      "This standalone check does not imply full manufacturing readiness.",
      report_status_name(verdict), report->count, report->pass_count,
      report->fail_count, report->unverified_count);
  evidence.message = message;
  evidence.source_artifact_key = "result.dfm_report";
  evidence.has_actual = true;
  evidence.actual = (double)report->fail_count;
  evidence.unit = "failed_findings";
  return copper_design_state_record_evidence(state, &evidence, error);
}

static int command_user_dfm(int argc, char **argv, bool instructions) {
  const char *board_path = argv[3];
  const char *rules_path = cli_option_value(argc, argv, "--rules");
  char rules_env[CLI_PATH_MAX];
  if (!rules_path && cli_copy_environment_value("COPPER_FAB_RULES", rules_env,
                                                sizeof(rules_env)))
    rules_path = rules_env;
  const char *edge_type = cli_option_value(argc, argv, "--edge");
  const char *mask_color_arg = cli_option_value(argc, argv, "--mask-color");
  const char *mask_color = NULL;
  if (mask_color_arg) {
    if (!strcmp(mask_color_arg, "green") || !strcmp(mask_color_arg, "red") ||
        !strcmp(mask_color_arg, "yellow") || !strcmp(mask_color_arg, "blue") ||
        !strcmp(mask_color_arg, "purple"))
      mask_color = "standard";
    else if (!strcmp(mask_color_arg, "black") ||
             !strcmp(mask_color_arg, "white"))
      mask_color = "black_white";
    else {
      fprintf(stderr, "ERROR: --mask-color must be green, red, yellow, blue, "
                      "purple, black, or white\n");
      return 64;
    }
  }
  const char *copper_arg = cli_option_value(argc, argv, "--copper-oz");
  const char *output_path =
      cli_option_value(argc, argv, instructions ? "--out" : "--report");
  const char *json_output_path =
      instructions ? NULL : cli_option_value(argc, argv, "--json");
  const char *project_dir = cli_option_value(argc, argv, "--project");
  if (!rules_path) {
    fprintf(stderr, "ERROR: pass --rules FILE.rules or set COPPER_FAB_RULES\n");
    return 64;
  }
  if (instructions && !output_path) {
    fprintf(stderr,
            "ERROR: manufacturing-instructions requires --out FILE.md\n");
    return 64;
  }
  if (edge_type && strcmp(edge_type, "routed") && strcmp(edge_type, "vcut")) {
    fprintf(stderr, "ERROR: --edge must be routed or vcut\n");
    return 64;
  }
  uint32_t copper_oz_x10 = 0;
  if (copper_arg) {
    if (!strcmp(copper_arg, "1"))
      copper_oz_x10 = 10;
    else if (!strcmp(copper_arg, "2"))
      copper_oz_x10 = 20;
    else if (!strcmp(copper_arg, "2.5"))
      copper_oz_x10 = 25;
    else if (!strcmp(copper_arg, "3.5"))
      copper_oz_x10 = 35;
    else if (!strcmp(copper_arg, "4.5"))
      copper_oz_x10 = 45;
    else {
      fprintf(stderr,
              "ERROR: --copper-oz must be one of 1, 2, 2.5, 3.5, 4.5\n");
      return 64;
    }
  }
  Arena arena;
  char *report_text = NULL;
  size_t report_length = 0u;
  ReportStatus verdict;
  FabRuleSet rules;
  CopperReport dfm_report;
  Board board = {0};
  BoardDiag diag = {0};
  if (run_dfm_command(board_path, rules_path, copper_oz_x10, edge_type,
                      mask_color, &report_text, &report_length, &verdict,
                      &rules, &dfm_report, &board, &diag, &arena) != 0)
    return 1;

  Arena state_arena;
  CopperProject project = {0};
  CopperDesignState state = {0};
  bool state_open = false;
  bool created_candidate = false;
  uint64_t candidate_revision = 0u;
  char state_report_path[FS_PATH_MAX];
  char absolute_board[FS_PATH_MAX];
  char absolute_rules[FS_PATH_MAX];
  const char *dfm_report_path = instructions ? NULL : output_path;
  if (project_dir != NULL) {
    arena_init(&state_arena, 65536u);
    if (!cli_open_project_state(project_dir, &state_arena, &project, &state,
                                true)) {
      arena_destroy(&state_arena);
      arena_destroy(&arena);
      return 1;
    }
    state_open = true;
    if (!copper_design_state_has_candidate(&state)) {
      CopperDesignStateError state_error;
      CopperDesignStateStatus state_status =
          copper_design_state_create_candidate(&state, &candidate_revision,
                                               &state_error);
      if (state_status != COPPER_DESIGN_STATE_OK) {
        fprintf(stderr,
                "ERROR: DFM ran but could not create state candidate: %s\n",
                state_error.message);
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
        arena_destroy(&arena);
        return 1;
      }
      created_candidate = true;
    } else {
      candidate_revision = copper_design_state_candidate_revision(&state);
    }
    if (dfm_report_path == NULL) {
      char filename[96];
      (void)snprintf(filename, sizeof(filename), "dfm_R%06llu.txt",
                     (unsigned long long)candidate_revision);
      if (fs_path_join(state_report_path, sizeof(state_report_path),
                       project.reports_dir, filename) != FS_OK) {
        fprintf(stderr, "ERROR: DFM report path exceeds filesystem limit\n");
        if (created_candidate)
          (void)copper_design_state_reject_candidate(&state, NULL);
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
        arena_destroy(&arena);
        return 1;
      }
      dfm_report_path = state_report_path;
    }
  }

  if (dfm_report_path != NULL) {
    FsStatus st = state_open
                      ? fs_write_file_atomic_replace(dfm_report_path,
                                                     report_text, report_length)
                      : fs_write_file_exclusive(dfm_report_path, report_text,
                                                report_length);
    if (st != FS_OK) {
      fprintf(stderr, "ERROR: report output failed: %s\n", fs_status_name(st));
      if (state_open && created_candidate)
        (void)copper_design_state_reject_candidate(&state, NULL);
      if (state_open) {
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
      }
      arena_destroy(&arena);
      return 1;
    }
    printf("Wrote DFM report: %s\n", dfm_report_path);
  } else if (!instructions) {
    fwrite(report_text, 1, report_length, stdout);
  }

  if (json_output_path != NULL) {
    size_t json_length = 0u;
    char *json_text = report_to_json(&dfm_report, &json_length);
    if (!json_text) {
      fprintf(stderr, "ERROR: could not serialize DFM JSON report\n");
      if (state_open && created_candidate)
        (void)copper_design_state_reject_candidate(&state, NULL);
      if (state_open) {
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
      }
      arena_destroy(&arena);
      return 1;
    }
    FsStatus json_status =
        state_open
            ? fs_write_file_atomic_replace(json_output_path, json_text,
                                           json_length)
            : fs_write_file_exclusive(json_output_path, json_text, json_length);
    free(json_text);
    if (json_status != FS_OK) {
      fprintf(stderr, "ERROR: DFM JSON output failed: %s\n",
              fs_status_name(json_status));
      if (state_open && created_candidate)
        (void)copper_design_state_reject_candidate(&state, NULL);
      if (state_open) {
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
      }
      arena_destroy(&arena);
      return 1;
    }
    printf("Wrote DFM JSON: %s\n", json_output_path);
  }

  if (instructions) {
    char native_layers[2048] = {0};
    size_t layer_used = 0;
    for (size_t li = 0; li < board.layer_count; ++li) {
      if (!board_layer_is_copper(board.layers[li].id))
        continue;
      const char *name = board_layer_name(board.layers[li].id);
      int wrote = snprintf(native_layers + layer_used,
                           sizeof(native_layers) - layer_used, "%s%s",
                           layer_used ? "," : "", name);
      if (wrote < 0 || (size_t)wrote >= sizeof(native_layers) - layer_used) {
        fprintf(stderr, "ERROR: board copper layer list too large\n");
        if (state_open) {
          if (created_candidate)
            (void)copper_design_state_reject_candidate(&state, NULL);
          copper_design_state_close(&state);
          arena_destroy(&state_arena);
        }
        arena_destroy(&arena);
        return 1;
      }
      layer_used += (size_t)wrote;
    }
    const char *standard_fab_layers[] = {"F.Mask", "B.Mask", "F.SilkS",
                                         "B.SilkS", "Edge.Cuts"};
    for (size_t li = 0;
         li < sizeof(standard_fab_layers) / sizeof(standard_fab_layers[0]);
         ++li) {
      int wrote = snprintf(native_layers + layer_used,
                           sizeof(native_layers) - layer_used, "%s%s",
                           layer_used ? "," : "", standard_fab_layers[li]);
      if (wrote < 0 || (size_t)wrote >= sizeof(native_layers) - layer_used) {
        fprintf(stderr, "ERROR: board fabrication layer list too large\n");
        if (state_open) {
          if (created_candidate)
            (void)copper_design_state_reject_candidate(&state, NULL);
          copper_design_state_close(&state);
          arena_destroy(&state_arena);
        }
        arena_destroy(&arena);
        return 1;
      }
      layer_used += (size_t)wrote;
    }
    char copper_weight[32] = "NOT SELECTED";
    if (copper_oz_x10) {
      if (copper_oz_x10 % 10 == 0)
        (void)snprintf(copper_weight, sizeof(copper_weight), "%u oz",
                       copper_oz_x10 / 10);
      else
        (void)snprintf(copper_weight, sizeof(copper_weight), "%u.%u oz",
                       copper_oz_x10 / 10, copper_oz_x10 % 10);
    }
    size_t cap = report_length + 8192u;
    char *doc = (char *)arena_alloc(&arena, cap);
    if (!doc) {
      if (state_open) {
        if (created_candidate)
          (void)copper_design_state_reject_candidate(&state, NULL);
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
      }
      arena_destroy(&arena);
      return 1;
    }
    int n = snprintf(
        doc, cap,
        "# Copper manufacturing handoff\n\n"
        "- Board: `%s`\n- Fabricator ruleset: `%s` (%s)\n"
        "- DFM verdict: **%s**\n- Copper weight selection: %s\n- Edge process: "
        "%s\n\n"
        "## Manufacturing gate\n\n"
        "This document is a preparation checklist, not a fabrication release. "
        "Do not upload the board for fabrication unless Copper reports PASS, "
        "native KiCad DRC passes, and the exported Gerber/Excellon files have "
        "been independently re-read and compared with the board. An UNVERIFIED "
        "result is not approval.\n\n"
        "## Required native KiCad validation and output\n\n"
        "1. Open the project using the target KiCad version and run ERC on the "
        "schematic.\n"
        "2. Run PCB DRC and resolve every violation.\n"
        "3. Export one Gerber per manufacturing layer: `%s`. Include any "
        "additional layers required by the selected stackup/process.\n"
        "4. Export Excellon drill files; confirm plated/non-plated and slot "
        "outputs.\n"
        "5. Export BOM and component-position files when assembly is ordered. "
        "Reconcile MPNs against the approved parts catalogue.\n"
        "6. Re-import the generated Gerber and Excellon outputs into Copper "
        "and verify copper, outline, drill count, drill sizes and pad "
        "correspondence.\n"
        "7. Review JLCPCB's current order page/process options; selected "
        "material, layer count, copper weight, finish, thickness and edge "
        "method must match this ruleset configuration.\n\n"
        "## Copper DFM findings\n\n%s\n\n"
        "## Release status\n\n"
        "- [ ] Copper DFM PASS\n- [ ] KiCad native DRC PASS\n- [ ] "
        "Gerber/Excellon read-back PASS\n- [ ] BOM and placement files "
        "reviewed (assembly only)\n- [ ] Selected JLCPCB process options "
        "reviewed\n",
        board_path, rules.ruleset ? rules.ruleset : "unknown",
        rules.fabricator ? rules.fabricator : "unknown",
        report_status_name(verdict), copper_weight,
        edge_type ? edge_type : "NOT SELECTED", native_layers, report_text);
    if (n < 0 || (size_t)n >= cap) {
      fprintf(stderr, "ERROR: manufacturing handoff text overflow\n");
      if (state_open) {
        if (created_candidate)
          (void)copper_design_state_reject_candidate(&state, NULL);
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
      }
      arena_destroy(&arena);
      return 1;
    }
    FsStatus st = fs_write_file_exclusive(output_path, doc, (size_t)n);
    if (st != FS_OK) {
      fprintf(stderr,
              "ERROR: output write failed: %s (existing files are never "
              "overwritten)\n",
              fs_status_name(st));
      if (state_open) {
        if (created_candidate)
          (void)copper_design_state_reject_candidate(&state, NULL);
        copper_design_state_close(&state);
        arena_destroy(&state_arena);
      }
      arena_destroy(&arena);
      return 1;
    }
    printf("Wrote manufacturing handoff: %s\nDFM verdict: %s\n", output_path,
           report_status_name(verdict));
  }

  if (state_open) {
    CopperDesignStateError state_error;
    CopperDesignStateStatus state_status = COPPER_DESIGN_STATE_OK;
    if (fs_path_absolute(absolute_board, sizeof(absolute_board), board_path) !=
            FS_OK ||
        fs_path_absolute(absolute_rules, sizeof(absolute_rules), rules_path) !=
            FS_OK ||
        !fs_file_exists(absolute_board) || !fs_file_exists(absolute_rules)) {
      state_status = COPPER_DESIGN_STATE_ERR_NOT_FOUND;
      (void)snprintf(
          state_error.message, sizeof(state_error.message),
          "Could not resolve board or fabrication rules for tracking.");
    }
    if (state_status == COPPER_DESIGN_STATE_OK)
      state_status = cli_register_state_file(
          &state, "input.board", COPPER_ARTIFACT_PCB, absolute_board,
          COPPER_ARTIFACT_PASS, NULL, 0u, &state_error);
    if (state_status == COPPER_DESIGN_STATE_OK)
      state_status = cli_register_state_file(
          &state, "input.fabrication_rules", COPPER_ARTIFACT_OTHER,
          absolute_rules, COPPER_ARTIFACT_PASS, NULL, 0u, &state_error);

    char generated_report_path[FS_PATH_MAX];
    if (fs_path_absolute(generated_report_path, sizeof(generated_report_path),
                         dfm_report_path) != FS_OK ||
        !fs_file_exists(generated_report_path)) {
      state_status = COPPER_DESIGN_STATE_ERR_IO;
      (void)snprintf(state_error.message, sizeof(state_error.message),
                     "Could not resolve the generated DFM report path.");
    }

    if (state_status == COPPER_DESIGN_STATE_OK) {
      const char *dependencies[] = {"input.board", "input.fabrication_rules"};
      CopperArtifactStatus artifact_status =
          verdict == REPORT_PASS   ? COPPER_ARTIFACT_PASS
          : verdict == REPORT_FAIL ? COPPER_ARTIFACT_FAIL
                                   : COPPER_ARTIFACT_UNVERIFIED;
      state_status = cli_register_state_file(
          &state, "result.dfm_report", COPPER_ARTIFACT_DFM_RESULT,
          generated_report_path, artifact_status, dependencies, 2u,
          &state_error);
    }
    if (state_status == COPPER_DESIGN_STATE_OK && instructions) {
      const char *dependencies[] = {"input.board", "input.fabrication_rules",
                                    "result.dfm_report"};
      state_status = cli_register_state_file(
          &state, "result.manufacturing_instructions", COPPER_ARTIFACT_REPORT,
          output_path, COPPER_ARTIFACT_UNVERIFIED, dependencies, 3u,
          &state_error);
    }

    if (state_status == COPPER_DESIGN_STATE_OK)
      state_status =
          cli_record_dfm_evidence(&state, &dfm_report, verdict, &state_error);

    if (state_status == COPPER_DESIGN_STATE_OK) {
      const char *inputs[] = {"input.board", "input.fabrication_rules",
                              "result.dfm_report"};
      CopperPipelineStageSpec stage;
      memset(&stage, 0, sizeof(stage));
      stage.stage = COPPER_STAGE_DFM_ROUTING;
      stage.status = COPPER_PIPELINE_UNVERIFIED;
      stage.summary =
          instructions
              ? "Standalone DFM check and manufacturing handoff instructions "
                "recorded; full DFM-guided routing remains unverified."
              : "Standalone DFM check recorded; full upstream generation and "
                "DFM-guided routing pipeline has not run.";
      stage.input_artifact_keys = inputs;
      stage.input_artifact_count = 3u;
      state_status =
          copper_design_state_set_pipeline_stage(&state, &stage, &state_error);
    }
    if (state_status == COPPER_DESIGN_STATE_OK) {
      char event_message[256];
      CopperDesignEventSpec event;
      memset(&event, 0, sizeof(event));
      (void)snprintf(
          event_message, sizeof(event_message),
          "Standalone DFM completed: %s; pass=%zu fail=%zu unverified=%zu. "
          "Full manufacturing readiness is not implied.",
          report_status_name(verdict), dfm_report.pass_count,
          dfm_report.fail_count, dfm_report.unverified_count);
      event.action = "dfm.checked";
      event.actor = "copper";
      event.target = "board";
      event.message = event_message;
      state_status =
          copper_design_state_record_event(&state, &event, &state_error);
    }
    if (state_status == COPPER_DESIGN_STATE_OK) {
      char filename[96];
      char state_report[FS_PATH_MAX];
      (void)snprintf(filename, sizeof(filename), "design_state_R%06llu.txt",
                     (unsigned long long)candidate_revision);
      if (fs_path_join(state_report, sizeof(state_report), project.reports_dir,
                       filename) == FS_OK &&
          copper_design_state_write_report(
              &state, COPPER_DESIGN_STATE_CANDIDATE, state_report,
              &state_error) == COPPER_DESIGN_STATE_OK) {
        printf("Design-state report: %s\n", state_report);
      } else {
        fprintf(stderr,
                "WARNING: DFM results tracked but state report could not be "
                "written: %s\n",
                state_error.message);
      }
      printf("Design state: candidate R%06llu | DFM evidence recorded | "
             "readiness remains advisory\n",
             (unsigned long long)candidate_revision);
    } else {
      fprintf(stderr, "ERROR: DFM ran but state integration failed: %s\n",
              state_error.message[0] != '\0'
                  ? state_error.message
                  : copper_design_state_status_name(state_status));
      if (created_candidate)
        (void)copper_design_state_reject_candidate(&state, NULL);
    }
    copper_design_state_close(&state);
    arena_destroy(&state_arena);
    if (state_status != COPPER_DESIGN_STATE_OK) {
      arena_destroy(&arena);
      return 1;
    }
  }

  int rc = verdict == REPORT_PASS ? 0 : verdict == REPORT_FAIL ? 2 : 3;
  arena_destroy(&arena);
  return rc;
}

static int command_dev_rules_validate(const char *path) {
  Arena arena;
  arena_init(&arena, 32768);
  FabRuleSet rules;
  char today[11];
  current_date_utc(today);
  FabStatus status = fab_rules_load(path, &arena, today, 90, &rules);
  if (status != FAB_OK) {
    fprintf(stderr, "FAIL: ruleset validation: %s\n", fab_status_name(status));
    arena_destroy(&arena);
    return 1;
  }
  printf(
      "PASS: %s / %s — %zu rules, all required fields and source dates valid\n",
      rules.fabricator, rules.ruleset, rules.rule_count);
  for (size_t i = 0; i < rules.rule_count; ++i)
    printf("  %-28s %-28s %lld nm  [%s]\n", rules.rules[i].id,
           rules.rules[i].kind, (long long)rules.rules[i].value,
           rules.rules[i].retrieved);
  arena_destroy(&arena);
  return 0;
}

static bool suffix_is(const char *text, const char *suffix) {
  size_t a = strlen(text), b = strlen(suffix);
  if (a < b)
    return false;
  text += a - b;
  for (size_t i = 0; i < b; ++i)
    if (tolower((unsigned char)text[i]) != tolower((unsigned char)suffix[i]))
      return false;
  return true;
}

static int compare_entries(const void *lhs, const void *rhs) {
  const FsDirectoryEntry *a = (const FsDirectoryEntry *)lhs;
  const FsDirectoryEntry *b = (const FsDirectoryEntry *)rhs;
  return strcmp(a->name, b->name);
}

static bool safe_name(const char *name) {
  if (!name || !name[0] || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
    return false;
  for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
    if (!(isalnum(*p) || *p == '_' || *p == '-' || *p == '.'))
      return false;
  return strstr(name, "..") == NULL;
}

static FsStatus read_text(const char *path, char **text, size_t *length) {
  void *data = NULL;
  FsStatus status = fs_read_file(path, &data, length);
  if (status != FS_OK)
    return status;
  if (memchr(data, '\0', *length) != NULL) {
    free(data);
    return FS_ERR_IO;
  }
  *text = (char *)data;
  return FS_OK;
}

static IRNode *named(Arena *arena, const char *head) {
  return ir_node_list_named(arena, head);
}

static bool append_node(IRNode *parent, IRNode *child) {
  return parent && child && ir_list_append(parent, child) == IR_STATUS_OK;
}

static bool append_text(Arena *arena, IRNode *parent, const char *key,
                        const char *value) {
  IRNode *field = named(arena, key);
  return field &&
         append_node(field, ir_node_string(arena, value ? value : "")) &&
         append_node(parent, field);
}

static bool append_u64(Arena *arena, IRNode *parent, const char *key,
                       uint64_t value) {
  IRNode *field = named(arena, key);
  return field && append_node(field, ir_node_atom_u64(arena, value)) &&
         append_node(parent, field);
}

static bool append_i64(Arena *arena, IRNode *parent, const char *key,
                       int64_t value) {
  IRNode *field = named(arena, key);
  return field && append_node(field, ir_node_atom_i64(arena, value)) &&
         append_node(parent, field);
}

static bool write_ir_exclusive(const char *path, const IRNode *root) {
  char *text = NULL;
  size_t length = 0;
  IRError error = {0};
  IRWriteOptions options = ir_write_options_default();
  options.pretty = true;
  options.indent_width = 2;
  options.final_newline = true;
  if (ir_to_string(root, &options, &text, &length, &error) != IR_STATUS_OK)
    return false;
  FsStatus status = fs_write_file_exclusive(path, text, length);
  ir_string_free(text);
  return status == FS_OK;
}

static bool build_symbol_index(Arena *arena, const char *nickname,
                               const char *source_path, const char *stored_path,
                               const KicadSymbolLibrary *library,
                               IRNode **out) {
  IRNode *root = named(arena, "copper_kicad_symbol_library");
  IRNode *schema = named(arena, "schema");
  if (!root || !schema || !append_node(schema, ir_node_atom(arena, "1")) ||
      !append_node(root, schema) ||
      !append_text(arena, root, "nickname", nickname) ||
      !append_text(arena, root, "source_file", source_path) ||
      !append_text(arena, root, "stored_file", stored_path) ||
      !append_u64(arena, root, "kicad_version", library->format_version) ||
      !append_u64(arena, root, "symbol_count", library->symbol_count))
    return false;

  for (size_t i = 0; i < library->symbol_count; ++i) {
    const KicadSymbolAsset *symbol = &library->symbols[i];
    IRNode *item = named(arena, "symbol");
    if (!item || !append_node(item, ir_node_string(arena, symbol->name)) ||
        !append_u64(arena, item, "pin_count", symbol->pin_count) ||
        !append_node(item,
                     named(arena, symbol->pins_inherited ? "inherited_pins"
                                                         : "local_pins")))
      return false;
    if (symbol->extends &&
        !append_text(arena, item, "extends", symbol->extends))
      return false;
    if (symbol->footprint_filter &&
        !append_text(arena, item, "default_footprint",
                     symbol->footprint_filter))
      return false;
    if (symbol->datasheet &&
        !append_text(arena, item, "datasheet", symbol->datasheet))
      return false;
    for (size_t p = 0; p < symbol->pin_count; ++p) {
      IRNode *pin = named(arena, "pin");
      if (!pin || !append_text(arena, pin, "number", symbol->pins[p].number) ||
          !append_text(arena, pin, "name", symbol->pins[p].name) ||
          !append_text(arena, pin, "electrical_type",
                       symbol->pins[p].electrical_type) ||
          !append_u64(arena, pin, "unit", symbol->pins[p].unit) ||
          !append_u64(arena, pin, "body_style", symbol->pins[p].body_style) ||
          !append_node(item, pin))
        return false;
    }
    if (!append_node(root, item))
      return false;
  }
  *out = root;
  return true;
}

static bool build_footprint_index_entry(Arena *arena, IRNode *root,
                                        const KicadFootprintAsset *fp,
                                        const char *filename) {
  IRNode *item = named(arena, "footprint");
  if (!item || !append_node(item, ir_node_string(arena, fp->name)) ||
      !append_text(arena, item, "file", filename) ||
      !append_u64(arena, item, "pad_count", fp->pad_count))
    return false;
  if (fp->description &&
      !append_text(arena, item, "description", fp->description))
    return false;
  if (fp->tags && !append_text(arena, item, "tags", fp->tags))
    return false;
  for (size_t i = 0; i < fp->pad_count; ++i) {
    const KicadFootprintPad *pad = &fp->pads[i];
    IRNode *p = named(arena, "pad");
    if (!p || !append_text(arena, p, "number", pad->number) ||
        !append_text(arena, p, "type", pad->type) ||
        !append_text(arena, p, "shape", pad->shape) ||
        !append_i64(arena, p, "x_nm", pad->x_nm) ||
        !append_i64(arena, p, "y_nm", pad->y_nm) ||
        !append_i64(arena, p, "rotation_mdeg", pad->rotation_mdeg) ||
        !append_i64(arena, p, "size_x_nm", pad->size_x_nm) ||
        !append_i64(arena, p, "size_y_nm", pad->size_y_nm) ||
        !append_i64(arena, p, "drill_x_nm", pad->drill_x_nm) ||
        !append_i64(arena, p, "drill_y_nm", pad->drill_y_nm) ||
        !append_i64(arena, p, "drill_offset_x_nm", pad->drill_offset_x_nm) ||
        !append_i64(arena, p, "drill_offset_y_nm", pad->drill_offset_y_nm) ||
        !append_node(item, p))
      return false;
  }
  return append_node(root, item);
}

static int command_inspect_symbol(const char *path, const char *filter) {
  char *text = NULL;
  size_t length = 0;
  if (read_text(path, &text, &length) != FS_OK) {
    fprintf(stderr, "ERROR: cannot read %s\n", path);
    return 1;
  }
  Arena arena;
  arena_init(&arena, 65536);
  KicadSymbolLibrary library;
  KicadAssetError error;
  KicadAssetStatus status =
      kicad_symbol_library_parse(&arena, text, length, &library, &error);
  free(text);
  if (status != KICAD_ASSET_OK) {
    fprintf(stderr, "ERROR: %s: %s\n", kicad_asset_status_name(status),
            error.message ? error.message : "parse failure");
    if (error.ir_error.message)
      fprintf(stderr, "IR: %s at %zu:%zu\n", error.ir_error.message,
              error.ir_error.line, error.ir_error.column);
    arena_destroy(&arena);
    return 1;
  }
  printf("KiCad symbol library: %s\nVersion: %u\nSymbols: %zu\n", path,
         library.format_version, library.symbol_count);
  size_t shown = 0;
  for (size_t i = 0; i < library.symbol_count; ++i) {
    const KicadSymbolAsset *symbol = &library.symbols[i];
    if (filter && strcmp(filter, symbol->name) != 0)
      continue;
    printf("\n%s  pins=%zu", symbol->name, symbol->pin_count);
    if (symbol->extends)
      printf("  extends=%s", symbol->extends);
    if (symbol->pins_inherited)
      printf("  [parent pins require resolution]");
    puts("");
    for (size_t p = 0; p < symbol->pin_count; ++p)
      printf("  pin %-5s %-18s %-12s unit=%u\n", symbol->pins[p].number,
             symbol->pins[p].name, symbol->pins[p].electrical_type,
             symbol->pins[p].unit);
    ++shown;
  }
  if (filter && shown == 0) {
    fprintf(stderr, "ERROR: symbol '%s' not found\n", filter);
    arena_destroy(&arena);
    return 2;
  }
  arena_destroy(&arena);
  return 0;
}

static int command_inspect_footprint(const char *path) {
  char *text = NULL;
  size_t length = 0;
  if (read_text(path, &text, &length) != FS_OK) {
    fprintf(stderr, "ERROR: cannot read %s\n", path);
    return 1;
  }
  Arena arena;
  arena_init(&arena, 32768);
  KicadFootprintAsset fp;
  KicadAssetError error;
  KicadAssetStatus status =
      kicad_footprint_parse(&arena, text, length, &fp, &error);
  free(text);
  if (status != KICAD_ASSET_OK) {
    fprintf(stderr, "ERROR: %s: %s\n", kicad_asset_status_name(status),
            error.message ? error.message : "parse failure");
    arena_destroy(&arena);
    return 1;
  }
  printf("Footprint: %s\nPads: %zu\nDescription: %s\nTags: %s\n", fp.name,
         fp.pad_count, fp.description ? fp.description : "",
         fp.tags ? fp.tags : "");
  for (size_t i = 0; i < fp.pad_count; ++i) {
    const KicadFootprintPad *p = &fp.pads[i];
    printf("  pad %-4s %-12s %-10s at=(%lld,%lld)nm size=(%lld,%lld)nm "
           "drill=(%lld,%lld)nm\n",
           p->number, p->type, p->shape, (long long)p->x_nm, (long long)p->y_nm,
           (long long)p->size_x_nm, (long long)p->size_y_nm,
           (long long)p->drill_x_nm, (long long)p->drill_y_nm);
  }
  arena_destroy(&arena);
  return 0;
}

static int command_import_symbols(const char *nickname, const char *source,
                                  const char *asset_root) {
  if (!safe_name(nickname)) {
    fprintf(stderr, "ERROR: unsafe library nickname\n");
    return 2;
  }
  char *text = NULL;
  size_t length = 0;
  if (read_text(source, &text, &length) != FS_OK) {
    fprintf(stderr, "ERROR: cannot read symbol library\n");
    return 1;
  }
  Arena arena;
  arena_init(&arena, 1024 * 1024);
  KicadSymbolLibrary library;
  KicadAssetError error;
  KicadAssetStatus status =
      kicad_symbol_library_parse(&arena, text, length, &library, &error);
  if (status != KICAD_ASSET_OK) {
    fprintf(stderr, "ERROR: symbol import refused: %s: %s\n",
            kicad_asset_status_name(status),
            error.message ? error.message : "invalid library");
    free(text);
    arena_destroy(&arena);
    return 1;
  }

  char symbols_dir[CLI_PATH_MAX], index_dir[CLI_PATH_MAX];
  char stored[CLI_PATH_MAX], index_path[CLI_PATH_MAX];
  if (fs_path_join(symbols_dir, sizeof(symbols_dir), asset_root, "symbols") !=
          FS_OK ||
      fs_path_join(index_dir, sizeof(index_dir), asset_root, "index") !=
          FS_OK ||
      fs_create_directories(symbols_dir) != FS_OK ||
      fs_create_directories(index_dir) != FS_OK) {
    fprintf(stderr, "ERROR: could not create asset store directories\n");
    free(text);
    arena_destroy(&arena);
    return 1;
  }
  char filename[CLI_PATH_MAX];
  if (snprintf(filename, sizeof(filename), "%s.kicad_sym", nickname) < 0 ||
      fs_path_join(stored, sizeof(stored), symbols_dir, filename) != FS_OK) {
    free(text);
    arena_destroy(&arena);
    return 1;
  }
  if (snprintf(filename, sizeof(filename), "symbols-%s.cidx", nickname) < 0 ||
      fs_path_join(index_path, sizeof(index_path), index_dir, filename) !=
          FS_OK) {
    free(text);
    arena_destroy(&arena);
    return 1;
  }

  if (fs_file_exists(stored) || fs_file_exists(index_path)) {
    bool complete = fs_file_exists(stored) && fs_file_exists(index_path);
    printf("%s symbol library '%s'\n",
           complete ? "Already imported; skipped"
                    : "Incomplete existing import; refusing overwrite",
           nickname);
    free(text);
    arena_destroy(&arena);
    return complete ? 0 : 1;
  }

  IRNode *index = NULL;
  if (!build_symbol_index(&arena, nickname, source, stored, &library, &index)) {
    fprintf(stderr, "ERROR: could not build symbol asset index\n");
    free(text);
    arena_destroy(&arena);
    return 1;
  }
  if (fs_write_file_exclusive(stored, text, length) != FS_OK) {
    fprintf(stderr,
            "ERROR: cannot install source file (destination exists or I/O "
            "failed): %s\n",
            stored);
    free(text);
    arena_destroy(&arena);
    return 1;
  }
  if (!write_ir_exclusive(index_path, index)) {
    (void)fs_remove_tree(stored);
    fprintf(stderr, "ERROR: cannot write symbol index: %s\n", index_path);
    free(text);
    arena_destroy(&arena);
    return 1;
  }
  printf("Imported symbol library '%s': %zu symbols, stored at %s\n", nickname,
         library.symbol_count, stored);
  printf("Index: %s\n", index_path);
  free(text);
  arena_destroy(&arena);
  return 0;
}

static int command_import_footprints(const char *nickname,
                                     const char *source_dir,
                                     const char *asset_root) {
  if (!safe_name(nickname) || !fs_directory_exists(source_dir)) {
    fprintf(stderr, "ERROR: invalid nickname or footprint directory\n");
    return 2;
  }
  FsDirectoryListing listing;
  if (fs_list_directory(source_dir, &listing) != FS_OK) {
    fprintf(stderr, "ERROR: cannot list footprint library\n");
    return 1;
  }
  if (listing.count > 1)
    qsort(listing.entries, listing.count, sizeof(*listing.entries),
          compare_entries);

  char footprint_root[CLI_PATH_MAX], stored_dir[CLI_PATH_MAX];
  char index_dir[CLI_PATH_MAX], index_path[CLI_PATH_MAX];
  if (fs_path_join(footprint_root, sizeof(footprint_root), asset_root,
                   "footprints") != FS_OK ||
      fs_path_join(stored_dir, sizeof(stored_dir), footprint_root, nickname) !=
          FS_OK ||
      fs_path_join(index_dir, sizeof(index_dir), asset_root, "index") !=
          FS_OK ||
      fs_create_directories(footprint_root) != FS_OK ||
      fs_create_directories(index_dir) != FS_OK) {
    fs_free_directory_listing(&listing);
    fprintf(stderr, "ERROR: cannot create footprint asset store\n");
    return 1;
  }
  char pretty_name[CLI_PATH_MAX];
  if (snprintf(pretty_name, sizeof(pretty_name), "%s.pretty", nickname) < 0 ||
      fs_path_join(stored_dir, sizeof(stored_dir), footprint_root,
                   pretty_name) != FS_OK) {
    fs_free_directory_listing(&listing);
    return 1;
  }
  char idxname[CLI_PATH_MAX];
  if (snprintf(idxname, sizeof(idxname), "footprints-%s.cidx", nickname) < 0 ||
      fs_path_join(index_path, sizeof(index_path), index_dir, idxname) !=
          FS_OK) {
    fs_free_directory_listing(&listing);
    return 1;
  }
  if (fs_directory_exists(stored_dir) || fs_file_exists(index_path)) {
    bool complete =
        fs_directory_exists(stored_dir) && fs_file_exists(index_path);
    fs_free_directory_listing(&listing);
    printf("%s footprint library '%s'\n",
           complete ? "Already imported; skipped"
                    : "Incomplete existing import; refusing overwrite",
           nickname);
    return complete ? 0 : 1;
  }

  Arena index_arena;
  arena_init(&index_arena, 1024 * 1024);
  IRNode *index = named(&index_arena, "copper_kicad_footprint_library");
  IRNode *schema = named(&index_arena, "schema");
  if (!index || !schema ||
      !append_node(schema, ir_node_atom(&index_arena, "1")) ||
      !append_node(index, schema) ||
      !append_text(&index_arena, index, "nickname", nickname) ||
      !append_text(&index_arena, index, "source_directory", source_dir)) {
    arena_destroy(&index_arena);
    fs_free_directory_listing(&listing);
    return 1;
  }

  size_t imported = 0;
  bool import_failed = false;
  for (size_t i = 0; i < listing.count; ++i) {
    FsDirectoryEntry *entry = &listing.entries[i];
    if (!entry->is_regular_file || !suffix_is(entry->name, ".kicad_mod"))
      continue;
    char source_file[CLI_PATH_MAX], destination_file[CLI_PATH_MAX];
    if (fs_path_join(source_file, sizeof(source_file), source_dir,
                     entry->name) != FS_OK) {
      import_failed = true;
      break;
    }
    char *text = NULL;
    size_t length = 0;
    if (read_text(source_file, &text, &length) != FS_OK) {
      import_failed = true;
      break;
    }
    Arena one_arena;
    arena_init(&one_arena, 32768);
    KicadFootprintAsset fp;
    KicadAssetError error;
    KicadAssetStatus parse_status =
        kicad_footprint_parse(&one_arena, text, length, &fp, &error);
    if (parse_status != KICAD_ASSET_OK) {
      fprintf(stderr, "ERROR: invalid footprint %s: %s\n", source_file,
              error.message ? error.message
                            : kicad_asset_status_name(parse_status));
      arena_destroy(&one_arena);
      free(text);
      import_failed = true;
      break;
    }
    if (!build_footprint_index_entry(&index_arena, index, &fp, entry->name)) {
      arena_destroy(&one_arena);
      free(text);
      import_failed = true;
      break;
    }
    arena_destroy(&one_arena);
    if (fs_create_directories(stored_dir) != FS_OK &&
        !fs_directory_exists(stored_dir)) {
      free(text);
      import_failed = true;
      break;
    }
    if (fs_path_join(destination_file, sizeof(destination_file), stored_dir,
                     entry->name) != FS_OK ||
        fs_write_file_exclusive(destination_file, text, length) != FS_OK) {
      free(text);
      import_failed = true;
      break;
    }
    free(text);
    ++imported;
  }
  fs_free_directory_listing(&listing);

  if (import_failed || imported == 0) {
    (void)fs_remove_tree(stored_dir);
    arena_destroy(&index_arena);
    fprintf(
        stderr,
        "ERROR: no footprints imported; source library was empty or invalid\n");
    return 1;
  }
  if (!append_u64(&index_arena, index, "footprint_count", imported)) {
    (void)fs_remove_tree(stored_dir);
    arena_destroy(&index_arena);
    return 1;
  }
  if (!write_ir_exclusive(index_path, index)) {
    (void)fs_remove_tree(stored_dir);
    arena_destroy(&index_arena);
    fprintf(stderr, "ERROR: failed to write footprint index\n");
    return 1;
  }
  printf("Imported footprint library '%s': %zu footprints\n", nickname,
         imported);
  printf("Stored at: %s\nIndex: %s\n", stored_dir, index_path);
  arena_destroy(&index_arena);
  return 0;
}

static bool nickname_from_filename(const char *filename, const char *suffix,
                                   char *out, size_t out_capacity) {
  size_t length = strlen(filename);
  size_t suffix_length = strlen(suffix);
  if (length <= suffix_length || !suffix_is(filename, suffix))
    return false;
  size_t name_length = length - suffix_length;
  if (name_length >= out_capacity)
    return false;
  memcpy(out, filename, name_length);
  out[name_length] = '\0';
  return safe_name(out);
}

static int command_import_kicad(const char *symbols_dir,
                                const char *footprints_dir,
                                const char *asset_root) {
  size_t symbol_ok = 0, footprint_ok = 0, failures = 0;
  FsDirectoryListing listing;
  if (fs_list_directory(symbols_dir, &listing) != FS_OK) {
    fprintf(stderr, "ERROR: cannot list KiCad symbol directory: %s\n",
            symbols_dir);
    return 1;
  }
  if (listing.count > 1)
    qsort(listing.entries, listing.count, sizeof(*listing.entries),
          compare_entries);
  for (size_t i = 0; i < listing.count; ++i) {
    FsDirectoryEntry *entry = &listing.entries[i];
    if (!entry->is_regular_file || !suffix_is(entry->name, ".kicad_sym"))
      continue;
    char nickname[CLI_PATH_MAX], source[CLI_PATH_MAX];
    if (!nickname_from_filename(entry->name, ".kicad_sym", nickname,
                                sizeof(nickname)) ||
        fs_path_join(source, sizeof(source), symbols_dir, entry->name) !=
            FS_OK) {
      fprintf(stderr, "SKIP unsafe symbol library filename: %s\n", entry->name);
      ++failures;
      continue;
    }
    printf("\n[SYMBOL LIBRARY] %s\n", nickname);
    if (command_import_symbols(nickname, source, asset_root) == 0)
      ++symbol_ok;
    else
      ++failures;
  }
  fs_free_directory_listing(&listing);

  if (fs_list_directory(footprints_dir, &listing) != FS_OK) {
    fprintf(stderr, "ERROR: cannot list KiCad footprint directory: %s\n",
            footprints_dir);
    return 1;
  }
  if (listing.count > 1)
    qsort(listing.entries, listing.count, sizeof(*listing.entries),
          compare_entries);
  for (size_t i = 0; i < listing.count; ++i) {
    FsDirectoryEntry *entry = &listing.entries[i];
    if (!entry->is_directory || !suffix_is(entry->name, ".pretty"))
      continue;
    char nickname[CLI_PATH_MAX], source[CLI_PATH_MAX];
    if (!nickname_from_filename(entry->name, ".pretty", nickname,
                                sizeof(nickname)) ||
        fs_path_join(source, sizeof(source), footprints_dir, entry->name) !=
            FS_OK) {
      fprintf(stderr, "SKIP unsafe footprint library name: %s\n", entry->name);
      ++failures;
      continue;
    }
    printf("\n[FOOTPRINT LIBRARY] %s\n", nickname);
    if (command_import_footprints(nickname, source, asset_root) == 0)
      ++footprint_ok;
    else
      ++failures;
  }
  fs_free_directory_listing(&listing);

  printf("\nKiCad import summary: %zu symbol libraries, %zu footprint "
         "libraries, %zu failures\n",
         symbol_ok, footprint_ok, failures);
  printf("Asset root: %s\n", asset_root);
  return failures == 0 ? 0 : 1;
}

static bool parse_catalogue_file(const char *path, PartCatalogue *catalogue,
                                 Arena *arena) {
  PartCatalogueError error;
  PartCatalogueStatus status =
      part_catalogue_parse_file(arena, path, catalogue, &error);
  if (status != PART_CATALOGUE_OK) {
    fprintf(stderr, "INVALID: %s: %s (part index %zu, field %s)\n",
            part_catalogue_status_name(status),
            error.message ? error.message : "catalogue parsing failed",
            error.item_index, error.field ? error.field : "-");
    return false;
  }
  return true;
}

static bool option_value(int argc, char **argv, const char *option,
                         const char **out);

static int command_catalogue_create(const char *path) {
  Arena arena;
  arena_init(&arena, 4096);

  IRNode *root = named(&arena, "copper_parts");
  IRNode *schema = named(&arena, "schema");
  bool ok =
      root && schema &&
      append_node(schema,
                  ir_node_atom_u64(&arena, PART_CATALOGUE_SCHEMA_VERSION)) &&
      append_node(root, schema) && write_ir_exclusive(path, root);
  arena_destroy(&arena);

  if (!ok) {
    fprintf(stderr,
            "ERROR: cannot create catalogue '%s' (file may already exist or "
            "path is invalid)\n",
            path);
    return 1;
  }
  printf("Created empty Copper part catalogue: %s\n", path);
  puts("Add at least one (part ...) record, then validate before installing; "
       "empty catalogues are rejected.");
  return 0;
}

static int command_catalogue_validate(int argc, char **argv) {
  const char *path = argv[3];
  const char *symbols_root = NULL;
  const char *footprints_root = NULL;
  (void)option_value(argc, argv, "--symbols-root", &symbols_root);
  (void)option_value(argc, argv, "--footprints-root", &footprints_root);
  if (!!symbols_root != !!footprints_root) {
    fprintf(stderr,
            "ERROR: provide both --symbols-root and --footprints-root\n");
    return 2;
  }

  Arena arena;
  arena_init(&arena, 65536);
  PartCatalogue catalogue;
  bool ok = parse_catalogue_file(path, &catalogue, &arena);
  if (ok) {
    size_t verified = 0;
    for (size_t i = 0; i < catalogue.part_count; ++i)
      if (part_record_sources_verified(&catalogue.parts[i]))
        ++verified;
    printf("PASS catalogue schema %u: %zu parts (%zu with verified sources)\n",
           catalogue.schema_version, catalogue.part_count, verified);
    if (symbols_root && footprints_root) {
      KicadAssetValidationReport report;
      KicadAssetError error;
      KicadAssetStatus status = kicad_part_catalogue_validate_paths(
          &arena, &catalogue, symbols_root, footprints_root, &report, &error);
      printf("KiCad assets: %zu/%zu parts passed, %zu failed\n",
             report.passed_parts, report.checked_parts, report.failed_parts);
      if (status != KICAD_ASSET_OK) {
        fprintf(stderr, "ASSET VALIDATION FAILED: %s: %s (part index %zu)\n",
                kicad_asset_status_name(status),
                error.message ? error.message : "asset mismatch",
                error.item_index);
        ok = false;
      }
    } else {
      puts("KiCad asset validation: NOT RUN (no symbol/footprint roots "
           "supplied).");
    }
    puts("A schema pass alone is not proof of KiCad asset or electrical-model "
         "compatibility.");
  }
  arena_destroy(&arena);
  return ok ? 0 : 2;
}

static bool default_user_root(char *out, size_t capacity) {
  char override[CLI_PATH_MAX];
  if (cli_copy_environment_value("COPPER_HOME", override, sizeof(override)) &&
      override[0])
    return fs_path_join(out, capacity, override, "catalogues") == FS_OK;
#ifdef _WIN32
  char appdata[CLI_PATH_MAX];
  if (!cli_copy_environment_value("APPDATA", appdata, sizeof(appdata)) ||
      !appdata[0])
    return false;
  char base[CLI_PATH_MAX];
  return fs_path_join(base, sizeof(base), appdata, "CopperV2") == FS_OK &&
         fs_path_join(out, capacity, base, "catalogues") == FS_OK;
#else
  char xdg[CLI_PATH_MAX], home[CLI_PATH_MAX];
  bool have_xdg = cli_copy_environment_value("XDG_DATA_HOME", xdg, sizeof(xdg));
  bool have_home = cli_copy_environment_value("HOME", home, sizeof(home));
  char base[CLI_PATH_MAX];
  if (have_xdg && xdg[0]) {
    if (fs_path_join(base, sizeof(base), xdg, "copperv2") != FS_OK)
      return false;
  } else {
    if (!have_home || !home[0] ||
        fs_path_join(base, sizeof(base), home, ".local/share/copperv2") !=
            FS_OK)
      return false;
  }
  return fs_path_join(out, capacity, base, "catalogues") == FS_OK;
#endif
}

static bool option_value(int argc, char **argv, const char *option,
                         const char **out) {
  for (int i = 0; i + 1 < argc; ++i) {
    if (strcmp(argv[i], option) == 0) {
      *out = argv[i + 1];
      return true;
    }
  }
  return false;
}

static int command_catalogue_install(int argc, char **argv) {
  const char *source = argv[3];
  const char *scope = NULL;
  char project_root_env[CLI_PATH_MAX];
  const char *project_root =
      cli_copy_environment_value("COPPER_PROJECT", project_root_env,
                                 sizeof(project_root_env))
          ? project_root_env
          : NULL;
  const char *user_root_arg = NULL;
  const char *symbols_root = NULL;
  const char *footprints_root = NULL;
  (void)option_value(argc, argv, "--scope", &scope);
  (void)option_value(argc, argv, "--project-root", &project_root);
  (void)option_value(argc, argv, "--user-root", &user_root_arg);
  (void)option_value(argc, argv, "--symbols-root", &symbols_root);
  (void)option_value(argc, argv, "--footprints-root", &footprints_root);
  if (!!symbols_root != !!footprints_root) {
    fprintf(stderr,
            "ERROR: provide both --symbols-root and --footprints-root\n");
    return 2;
  }
  if (!scope || (strcmp(scope, "user") != 0 && strcmp(scope, "project") != 0)) {
    fprintf(stderr, "ERROR: --scope must be user or project\n");
    return 2;
  }
  char destination_dir[CLI_PATH_MAX];
  if (strcmp(scope, "project") == 0) {
    char root[CLI_PATH_MAX];
    if (!project_root) {
      if (fs_get_current_directory(root, sizeof(root)) != FS_OK)
        return 1;
      project_root = root;
      char local[CLI_PATH_MAX];
      if (fs_path_join(local, sizeof(local), project_root, ".copper") !=
              FS_OK ||
          fs_path_join(destination_dir, sizeof(destination_dir), local,
                       "catalogues") != FS_OK)
        return 1;
    } else {
      char local[CLI_PATH_MAX];
      if (fs_path_join(local, sizeof(local), project_root, ".copper") !=
              FS_OK ||
          fs_path_join(destination_dir, sizeof(destination_dir), local,
                       "catalogues") != FS_OK)
        return 1;
    }
  } else if (user_root_arg) {
    if (fs_path_join(destination_dir, sizeof(destination_dir), user_root_arg,
                     "catalogues") != FS_OK)
      return 1;
  } else if (!default_user_root(destination_dir, sizeof(destination_dir))) {
    fprintf(stderr, "ERROR: cannot determine user catalogue directory; set "
                    "COPPER_HOME or --user-root\n");
    return 1;
  }

  Arena arena;
  arena_init(&arena, 65536);
  PartCatalogue catalogue;
  if (!parse_catalogue_file(source, &catalogue, &arena)) {
    arena_destroy(&arena);
    return 2;
  }
  if (symbols_root && footprints_root) {
    KicadAssetValidationReport report;
    KicadAssetError asset_error;
    KicadAssetStatus asset_status = kicad_part_catalogue_validate_paths(
        &arena, &catalogue, symbols_root, footprints_root, &report,
        &asset_error);
    if (asset_status != KICAD_ASSET_OK) {
      fprintf(
          stderr,
          "ERROR: catalogue asset validation failed: %s: %s (part index %zu)\n",
          kicad_asset_status_name(asset_status),
          asset_error.message ? asset_error.message : "asset mismatch",
          asset_error.item_index);
      arena_destroy(&arena);
      return 2;
    }
    printf("KiCad assets validated: %zu parts\n", report.passed_parts);
  }
  char basename[CLI_PATH_MAX], destination[CLI_PATH_MAX];
  if (fs_path_basename(basename, sizeof(basename), source) != FS_OK ||
      fs_create_directories(destination_dir) != FS_OK ||
      fs_path_join(destination, sizeof(destination), destination_dir,
                   basename) != FS_OK) {
    arena_destroy(&arena);
    fprintf(stderr, "ERROR: invalid catalogue install path\n");
    return 1;
  }
  FsStatus copied = fs_copy_file_exclusive(source, destination);
  if (copied != FS_OK) {
    arena_destroy(&arena);
    fprintf(stderr,
            "ERROR: install failed (%s). Existing catalogues are never "
            "overwritten.\n",
            fs_status_name(copied));
    return 1;
  }
  printf("Installed catalogue '%s' (%zu parts) into %s scope:\n%s\n", basename,
         catalogue.part_count, scope, destination);
  arena_destroy(&arena);
  return 0;
}

static int command_catalogue_list(int argc, char **argv) {
  const char *scope = NULL;
  char project_root_env[CLI_PATH_MAX];
  const char *project_root =
      cli_copy_environment_value("COPPER_PROJECT", project_root_env,
                                 sizeof(project_root_env))
          ? project_root_env
          : NULL;
  const char *user_root_arg = NULL;
  (void)option_value(argc, argv, "--scope", &scope);
  (void)option_value(argc, argv, "--project-root", &project_root);
  (void)option_value(argc, argv, "--user-root", &user_root_arg);
  if (!scope || (strcmp(scope, "user") != 0 && strcmp(scope, "project") != 0)) {
    fprintf(stderr, "ERROR: --scope must be user or project\n");
    return 2;
  }
  char directory[CLI_PATH_MAX], base[CLI_PATH_MAX];
  if (strcmp(scope, "project") == 0) {
    if (!project_root && fs_get_current_directory(base, sizeof(base)) != FS_OK)
      return 1;
    if (!project_root)
      project_root = base;
    if (fs_path_join(base, sizeof(base), project_root, ".copper") != FS_OK ||
        fs_path_join(directory, sizeof(directory), base, "catalogues") != FS_OK)
      return 1;
  } else if (user_root_arg) {
    if (fs_path_join(directory, sizeof(directory), user_root_arg,
                     "catalogues") != FS_OK)
      return 1;
  } else if (!default_user_root(directory, sizeof(directory)))
    return 1;

  FsDirectoryListing listing;
  FsStatus status = fs_list_directory(directory, &listing);
  if (status == FS_ERR_NOT_DIRECTORY) {
    printf("No %s catalogues installed at %s\n", scope, directory);
    return 0;
  }
  if (status != FS_OK) {
    fprintf(stderr, "ERROR: cannot read %s\n", directory);
    return 1;
  }
  if (listing.count > 1)
    qsort(listing.entries, listing.count, sizeof(*listing.entries),
          compare_entries);
  printf("%s catalogues: %s\n", scope, directory);
  size_t count = 0;
  for (size_t i = 0; i < listing.count; ++i) {
    if (listing.entries[i].is_regular_file &&
        suffix_is(listing.entries[i].name, ".parts")) {
      puts(listing.entries[i].name);
      ++count;
    }
  }
  if (!count)
    puts("(none)");
  fs_free_directory_listing(&listing);
  return 0;
}

static bool copy_cli_text(char *out, size_t capacity, const char *text) {
  if (!out || capacity == 0 || !text)
    return false;
  size_t length = strlen(text);
  if (length >= capacity)
    return false;
  memcpy(out, text, length + 1);
  return true;
}

static int find_part_in_scope(const char *directory, const char *part_id,
                              const char *scope_name, bool *out_found) {
  *out_found = false;
  FsDirectoryListing listing;
  FsStatus fs = fs_list_directory(directory, &listing);
  if (fs == FS_ERR_NOT_DIRECTORY || fs == FS_ERR_NOT_FOUND)
    return 0;
  if (fs != FS_OK) {
    fprintf(stderr, "ERROR: cannot enumerate %s catalogue scope: %s\n",
            scope_name, directory);
    return 2;
  }
  if (listing.count > 1)
    qsort(listing.entries, listing.count, sizeof(*listing.entries),
          compare_entries);

  size_t matches = 0;
  char match_path[CLI_PATH_MAX] = {0};
  char match_id[CLI_PATH_MAX] = {0};
  char match_manufacturer[CLI_PATH_MAX] = {0};
  char match_mpn[CLI_PATH_MAX] = {0};
  char match_symbol[CLI_PATH_MAX] = {0};
  char match_footprint[CLI_PATH_MAX] = {0};
  char match_model[CLI_PATH_MAX] = {0};
  bool match_verified = false;

  for (size_t i = 0; i < listing.count; ++i) {
    if (!listing.entries[i].is_regular_file ||
        !suffix_is(listing.entries[i].name, ".parts"))
      continue;
    char path[CLI_PATH_MAX];
    if (fs_path_join(path, sizeof(path), directory, listing.entries[i].name) !=
        FS_OK) {
      fs_free_directory_listing(&listing);
      return 2;
    }
    Arena arena;
    arena_init(&arena, 65536);
    PartCatalogue catalogue;
    PartCatalogueError error;
    PartCatalogueStatus status =
        part_catalogue_parse_file(&arena, path, &catalogue, &error);
    if (status != PART_CATALOGUE_OK) {
      fprintf(stderr, "ERROR: invalid installed catalogue %s: %s\n", path,
              error.message ? error.message
                            : part_catalogue_status_name(status));
      arena_destroy(&arena);
      fs_free_directory_listing(&listing);
      return 2;
    }

    const PartRecord *part = part_catalogue_find(&catalogue, part_id);
    if (part) {
      ++matches;
      if (matches == 1) {
        bool copied =
            copy_cli_text(match_path, sizeof(match_path), path) &&
            copy_cli_text(match_id, sizeof(match_id), part->id) &&
            copy_cli_text(match_manufacturer, sizeof(match_manufacturer),
                          part->manufacturer ? part->manufacturer : "") &&
            copy_cli_text(match_mpn, sizeof(match_mpn),
                          part->mpn ? part->mpn : "") &&
            copy_cli_text(match_symbol, sizeof(match_symbol),
                          part->symbol_id ? part->symbol_id : "") &&
            copy_cli_text(match_footprint, sizeof(match_footprint),
                          part->footprint_id ? part->footprint_id : "") &&
            copy_cli_text(match_model, sizeof(match_model),
                          part->model_id ? part->model_id : "");
        if (!copied) {
          arena_destroy(&arena);
          fs_free_directory_listing(&listing);
          fprintf(stderr, "ERROR: part record contains a field longer than the "
                          "CLI output limit\n");
          return 2;
        }
        match_verified = part_record_sources_verified(part);
      }
    }
    arena_destroy(&arena);
  }

  fs_free_directory_listing(&listing);
  if (matches > 1) {
    fprintf(stderr,
            "ERROR: part id '%s' appears in %zu catalogues in %s scope; "
            "resolve the duplicate explicitly\n",
            part_id, matches, scope_name);
    return 2;
  }
  if (matches == 1) {
    printf("FOUND in %s scope: %s\n", scope_name, match_path);
    printf("  id: %s\n  manufacturer: %s\n  mpn: %s\n  symbol: %s\n  "
           "footprint: %s\n  model: %s\n",
           match_id, match_manufacturer, match_mpn, match_symbol,
           match_footprint, match_model);
    printf("  sources: %s\n", match_verified ? "verified" : "UNVERIFIED");
    *out_found = true;
  }
  return 0;
}

static PartKind cli_parse_part_kind(const char *text) {
  if (!text)
    return PART_KIND_INVALID;
  if (!strcmp(text, "R") || !strcmp(text, "resistor"))
    return PART_KIND_RESISTOR;
  if (!strcmp(text, "C") || !strcmp(text, "capacitor"))
    return PART_KIND_CAPACITOR;
  if (!strcmp(text, "L") || !strcmp(text, "inductor"))
    return PART_KIND_INDUCTOR;
  if (!strcmp(text, "D") || !strcmp(text, "diode") || !strcmp(text, "led"))
    return PART_KIND_DIODE;
  if (!strcmp(text, "Q") || !strcmp(text, "transistor"))
    return PART_KIND_TRANSISTOR;
  if (!strcmp(text, "M") || !strcmp(text, "mosfet"))
    return PART_KIND_MOSFET;
  if (!strcmp(text, "U") || !strcmp(text, "ic") || !strcmp(text, "mcu"))
    return PART_KIND_IC;
  if (!strcmp(text, "J") || !strcmp(text, "connector"))
    return PART_KIND_CONNECTOR;
  if (!strcmp(text, "S") || !strcmp(text, "switch"))
    return PART_KIND_SWITCH;
  return PART_KIND_INVALID;
}

static int command_catalogue_search(int argc, char **argv) {
  if (argc < 4)
    return 64;
  const char *path = argv[3];
  const char *kind = cli_option_value(argc, argv, "--kind");
  const char *manufacturer = cli_option_value(argc, argv, "--manufacturer");
  const char *mpn = cli_option_value(argc, argv, "--mpn");
  const char *package = cli_option_value(argc, argv, "--package");
  const char *symbol = cli_option_value(argc, argv, "--symbol");
  const char *footprint = cli_option_value(argc, argv, "--footprint");
  const char *model = cli_option_value(argc, argv, "--model");
  const char *text_query = cli_option_value(argc, argv, "--text");
  const char *source_arg = cli_option_value(argc, argv, "--source");

  DesignCatalogueSource source = DESIGN_CATALOGUE_KICAD;
  if (source_arg) {
    if (!strcmp(source_arg, "kicad"))
      source = DESIGN_CATALOGUE_KICAD;
    else if (!strcmp(source_arg, "user"))
      source = DESIGN_CATALOGUE_USER;
    else if (!strcmp(source_arg, "supplier"))
      source = DESIGN_CATALOGUE_SUPPLIER;
    else {
      fprintf(stderr, "ERROR: --source must be kicad, user, or supplier\n");
      return 64;
    }
  }
  PartKind parsed_kind = cli_parse_part_kind(kind);
  if (kind && parsed_kind == PART_KIND_INVALID) {
    fprintf(stderr, "ERROR: unsupported --kind '%s'\n", kind);
    return 64;
  }

  Arena arena;
  arena_init(&arena, 32768u);
  PartCatalogue catalogue;
  PartCatalogueError error;
  PartCatalogueStatus ps =
      part_catalogue_parse_file(&arena, path, &catalogue, &error);
  if (ps != PART_CATALOGUE_OK) {
    fprintf(stderr, "ERROR: catalogue load failed: %s field=%s message=%s\n",
            part_catalogue_status_name(ps), error.field ? error.field : "-",
            error.message ? error.message : "-");
    arena_destroy(&arena);
    return 1;
  }

  DesignCatalogueView view;
  memset(&view, 0, sizeof(view));
  view.catalogue = &catalogue;
  view.source = source;
  view.name = path;
  view.priority = design_catalogue_default_priority(source);

  DesignPartQuery query;
  memset(&query, 0, sizeof(query));
  query.kind = parsed_kind;
  query.manufacturer = manufacturer;
  query.mpn = mpn;
  query.package = package;
  query.symbol_id = symbol;
  query.footprint_id = footprint;
  query.model_id = model;
  query.text = text_query;
  query.require_symbol =
      cli_option_value(argc, argv, "--require-symbol") != NULL;
  query.require_footprint =
      cli_option_value(argc, argv, "--require-footprint") != NULL;
  query.require_model = cli_option_value(argc, argv, "--require-model") != NULL;
  query.require_verified_identity =
      cli_option_value(argc, argv, "--require-verified") != NULL;

  DesignResolveResult result;
  DesignResolveStatus rs =
      design_resolve_part(&arena, &view, 1, &query, &result);
  printf("Catalogue: %s\nSource: %s (priority %d)\nCandidates: "
         "%zu\nResolution: %s\n",
         path, design_catalogue_source_name(source), view.priority,
         result.candidate_count, design_resolve_status_name(rs));
  for (size_t i = 0; i < result.candidate_count; ++i) {
    const DesignResolveCandidate *c = &result.candidates[i];
    const PartRecord *part = c->part;
    printf("%c %s  score=%d  manufacturer=%s  mpn=%s  package=%s\n",
           (i == 0 ? '*' : ' '), part->id ? part->id : "(no-id)", c->score,
           part->manufacturer ? part->manufacturer : "UNKNOWN",
           part->mpn ? part->mpn : "UNKNOWN",
           part->package ? part->package : "UNKNOWN");
    printf("    symbol=%s footprint=%s model=%s pins=%zu missing=0x%08x\n",
           part->symbol_id ? part->symbol_id : "UNRESOLVED",
           part->footprint_id ? part->footprint_id : "UNRESOLVED",
           part->model_id ? part->model_id : "UNRESOLVED", part->pin_count,
           c->missing_fields);
    printf("    capabilities: symbol=%s footprint=%s simulation=%s "
           "manufacturing=%s identity=%s ratings=%s\n",
           c->usable_for_symbol ? "yes" : "no",
           c->usable_for_footprint ? "yes" : "no",
           c->usable_for_simulation ? "yes" : "no",
           c->usable_for_manufacturing ? "yes" : "no",
           c->identity_verified ? "verified" : "UNVERIFIED",
           c->ratings_complete ? "complete" : "INCOMPLETE");
  }
  arena_destroy(&arena);
  return rs == DESIGN_RESOLVE_OK           ? 0
         : rs == DESIGN_RESOLVE_AMBIGUOUS  ? 4
         : rs == DESIGN_RESOLVE_NOT_FOUND  ? 3
         : rs == DESIGN_RESOLVE_INCOMPLETE ? 2
                                           : 1;
}

static int command_catalogue_resolve(int argc, char **argv) {
  const char *part_id = argv[3];
  const char *project_root = NULL;
  const char *user_root_arg = NULL;
  const char *bundled_root_arg = NULL;
  (void)option_value(argc, argv, "--project-root", &project_root);
  (void)option_value(argc, argv, "--user-root", &user_root_arg);
  (void)option_value(argc, argv, "--bundled-root", &bundled_root_arg);

  char cwd[CLI_PATH_MAX], project_copper[CLI_PATH_MAX];
  if (!project_root) {
    if (fs_get_current_directory(cwd, sizeof(cwd)) != FS_OK)
      return 1;
    project_root = cwd;
  }
  char project_dir[CLI_PATH_MAX];
  if (fs_path_join(project_copper, sizeof(project_copper), project_root,
                   ".copper") != FS_OK ||
      fs_path_join(project_dir, sizeof(project_dir), project_copper,
                   "catalogues") != FS_OK)
    return 1;

  char user_dir[CLI_PATH_MAX];
  if (user_root_arg) {
    char user_home[CLI_PATH_MAX];
    if (fs_path_join(user_home, sizeof(user_home), user_root_arg,
                     "catalogues") != FS_OK)
      return 1;
    memcpy(user_dir, user_home, strlen(user_home) + 1);
  } else if (!default_user_root(user_dir, sizeof(user_dir))) {
    user_dir[0] = '\0';
  }

  char bundled_dir[CLI_PATH_MAX];
  if (bundled_root_arg) {
    if (!copy_cli_text(bundled_dir, sizeof(bundled_dir), bundled_root_arg)) {
      fprintf(stderr, "ERROR: --bundled-root path is too long\\n");
      return 2;
    }
  } else {
    if (fs_path_join(bundled_dir, sizeof(bundled_dir), ".", "catalogues") !=
        FS_OK)
      return 1;
  }

  const struct {
    const char *scope;
    const char *path;
  } scopes[] = {
      {"project", project_dir}, {"user", user_dir}, {"bundled", bundled_dir}};
  for (size_t i = 0; i < sizeof(scopes) / sizeof(scopes[0]); ++i) {
    if (!scopes[i].path || !scopes[i].path[0])
      continue;
    bool found = false;
    int status =
        find_part_in_scope(scopes[i].path, part_id, scopes[i].scope, &found);
    if (status != 0)
      return status;
    if (found)
      return 0;
  }
  printf("NOT FOUND: %s in project, user or bundled catalogue scope\n",
         part_id);
  return 3;
}

static bool cli_ensure_parent_directory(const char *file_path) {
  char parent[CLI_PATH_MAX];
  size_t length;
  if (!file_path || !file_path[0])
    return false;
  length = strlen(file_path);
  if (length >= sizeof(parent))
    return false;
  memcpy(parent, file_path, length + 1u);
  char *slash = strrchr(parent, '/');
  char *backslash = strrchr(parent, '\\');
  if (!slash || (backslash && backslash > slash))
    slash = backslash;
  if (!slash)
    return true;
  if (slash == parent)
    return true;
  *slash = '\0';
  FsStatus fs = fs_create_directories(parent);
  return fs == FS_OK || fs == FS_ERR_ALREADY_EXISTS;
}

static int command_design_import(int argc, char **argv) {
  if (argc < 4)
    return 2;
  const char *project_dir = argv[3];
  const char *out_path = cli_option_value(argc, argv, "--out");
  const char *netlist_path = cli_option_value(argc, argv, "--netlist");
  const char *report_path = cli_option_value(argc, argv, "--report");
  const char *manifest_path = cli_option_value(argc, argv, "--manifest");
  bool strict_parity = false;
  for (int i = 4; i < argc; ++i)
    if (strcmp(argv[i], "--strict-parity") == 0)
      strict_parity = true;
  const char *design_path;
  const char *diagnostic_path;
  Arena arena;
  CopperDesign design;
  CopperDesignImportOptions options;
  memset(&options, 0, sizeof(options));
  options.project_directory = project_dir;
  options.netlist_path = netlist_path;
  options.diagnostic_capacity = 256u;
  arena_init(&arena, 65536u);
  CopperDesignStatus status =
      copper_design_import_project(&arena, &options, &design);
  if (status != COPPER_DESIGN_OK) {
    size_t text_length = 0;
    char *text = diagnostic_report_to_text(&design.diagnostics, &text_length);
    (void)text_length;
    fprintf(stderr, "ERROR: project import failed: %s\n",
            copper_design_status_name(status));
    if (text) {
      fputs(text, stderr);
      free(text);
    }
    arena_destroy(&arena);
    return 1;
  }
  CopperProjectError workspace_error;
  CopperProjectStatus workspace_status =
      copper_project_ensure_workspace(&design.project, &workspace_error);
  if (workspace_status != COPPER_PROJECT_OK) {
    fprintf(stderr, "ERROR: could not create Copper workspace: %s\n",
            workspace_error.message
                ? workspace_error.message
                : copper_project_status_message(workspace_status));
    arena_destroy(&arena);
    return 1;
  }
  design_path = out_path ? out_path : design.project.design_file;
  diagnostic_path =
      report_path ? report_path : design.project.import_report_file;
  if (!manifest_path)
    manifest_path = design.project.manifest_file;
  if (!cli_ensure_parent_directory(design_path) ||
      !cli_ensure_parent_directory(diagnostic_path) ||
      !cli_ensure_parent_directory(manifest_path)) {
    fprintf(stderr, "ERROR: could not create output parent directories\n");
    arena_destroy(&arena);
    return 1;
  }
  FsStatus write_status = copper_design_json_write_file(&design, design_path);
  if (write_status != FS_OK) {
    fprintf(stderr, "ERROR: design JSON write failed: %s\n",
            fs_status_name(write_status));
    arena_destroy(&arena);
    return 1;
  }
  size_t report_length = 0;
  char *report_json =
      diagnostic_report_to_json(&design.diagnostics, &report_length);
  if (!report_json) {
    fprintf(stderr, "ERROR: diagnostic report serialization failed\n");
    arena_destroy(&arena);
    return 1;
  }
  write_status =
      fs_write_file_atomic_replace(diagnostic_path, report_json, report_length);
  free(report_json);
  if (write_status != FS_OK) {
    fprintf(stderr, "ERROR: diagnostic report write failed: %s\n",
            fs_status_name(write_status));
    arena_destroy(&arena);
    return 1;
  }
  write_status = copper_project_manifest_write_file(
      &design, design_path, diagnostic_path, manifest_path);
  if (write_status != FS_OK) {
    fprintf(stderr, "ERROR: project manifest write failed: %s\n",
            fs_status_name(write_status));
    arena_destroy(&arena);
    return 1;
  }
  size_t text_length = 0;
  char *text = diagnostic_report_to_text(&design.diagnostics, &text_length);
  (void)text_length;
  printf("Copper design import: OK\n");
  printf("Project: %s\n", design.name);
  printf(
      "Schematic symbols: %zu  Library symbols: %zu  Wires: %zu  Labels: %zu\n",
      design.schematic.symbol_count, design.schematic.library_symbol_count,
      design.schematic.wire_count, design.schematic.label_count);
  if (design.has_board)
    printf(
        "PCB footprints: %zu  Pads: %zu  Tracks: %zu  Vias: %zu  Zones: %zu\n",
        design.board.footprint_count, design.board.pad_count,
        design.board.track_count, design.board.via_count,
        design.board.zone_count);
  bool parity_pass = design.has_netlist &&
                     design.parity.missing_footprints == 0u &&
                     design.parity.symbols_without_footprint_assignment == 0u &&
                     design.parity.extra_footprints == 0u &&
                     design.parity.reference_mismatches == 0u &&
                     design.parity.footprint_mismatches == 0u &&
                     design.parity.pad_net_mismatches == 0u &&
                     design.parity.missing_pcb_pads == 0u &&
                     design.parity.unmapped_netlist_nodes == 0u;
  printf("Parity: %s | matched=%zu missing-footprints=%zu extra-footprints=%zu "
         "pad-net-checks=%zu pad-net-mismatches=%zu missing-pcb-pads=%zu "
         "unmapped-netlist-nodes=%zu\n",
         parity_pass ? "PASS" : (design.has_netlist ? "FAIL" : "UNVERIFIED"),
         design.parity.matched_components, design.parity.missing_footprints,
         design.parity.extra_footprints, design.parity.checked_pad_nets,
         design.parity.pad_net_mismatches, design.parity.missing_pcb_pads,
         design.parity.unmapped_netlist_nodes);
  printf("Design JSON: %s\nDiagnostics JSON: %s\nManifest: %s\n", design_path,
         diagnostic_path, manifest_path);
  if (text) {
    fputs(text, stdout);
    free(text);
  }
  arena_destroy(&arena);
  if (strict_parity && !parity_pass) {
    fprintf(
        stderr,
        "ERROR: strict schematic-to-PCB parity failed or was unverified.\n");
    return 3;
  }
  return 0;
}

static int command_design_resolve_part(int argc, char **argv) {
  if (argc < 4)
    return 64;
  const char *primary_path = argv[3];
  const char *part_id = cli_option_value(argc, argv, "--part-id");
  const char *kind_text = cli_option_value(argc, argv, "--kind");
  const char *mpn = cli_option_value(argc, argv, "--mpn");
  const char *manufacturer = cli_option_value(argc, argv, "--manufacturer");
  const char *package = cli_option_value(argc, argv, "--package");
  const char *symbol_id = cli_option_value(argc, argv, "--symbol");
  const char *footprint_id = cli_option_value(argc, argv, "--footprint");
  const char *model_id = cli_option_value(argc, argv, "--model");
  const char *text_query = cli_option_value(argc, argv, "--text");
  const char *source_text = cli_option_value(argc, argv, "--source");
  const char *out_path = cli_option_value(argc, argv, "--out");
  const char *symbol_root = cli_option_value(argc, argv, "--symbol-root");
  const char *footprint_root = cli_option_value(argc, argv, "--footprint-root");
  const char *copper_asset_root =
      cli_option_value(argc, argv, "--copper-asset-root");
  const char *project_directory =
      cli_option_value(argc, argv, "--project-root");
  const char *symbol_table_path =
      cli_option_value(argc, argv, "--sym-lib-table");
  const char *footprint_table_path =
      cli_option_value(argc, argv, "--fp-lib-table");

  if (!part_id && !kind_text && !mpn && !text_query && !symbol_id &&
      !footprint_id) {
    fprintf(stderr, "ERROR: provide at least one query field: --part-id, "
                    "--kind, --mpn, --text, --symbol or --footprint\n");
    return 64;
  }
  DesignCatalogueSource primary_source = DESIGN_CATALOGUE_USER;
  if (source_text) {
    if (strcmp(source_text, "kicad") == 0)
      primary_source = DESIGN_CATALOGUE_KICAD;
    else if (strcmp(source_text, "user") == 0)
      primary_source = DESIGN_CATALOGUE_USER;
    else if (strcmp(source_text, "supplier") == 0)
      primary_source = DESIGN_CATALOGUE_SUPPLIER;
    else {
      fprintf(stderr, "ERROR: --source must be kicad, user or supplier\n");
      return 64;
    }
  }
  PartKind kind = cli_parse_part_kind(kind_text);
  if (kind_text && kind == PART_KIND_INVALID) {
    fprintf(stderr, "ERROR: unsupported --kind '%s'\n", kind_text);
    return 64;
  }

  /* Repeated supplemental catalogue options are bounded and deterministic. */
  enum { MAX_CATALOGUES = 16 };
  const char *paths[MAX_CATALOGUES];
  DesignCatalogueSource sources[MAX_CATALOGUES];
  const char *names[MAX_CATALOGUES];
  size_t catalogue_count = 1u;
  paths[0] = primary_path;
  sources[0] = primary_source;
  names[0] = primary_path;
  for (int i = 4; i + 1 < argc; ++i) {
    DesignCatalogueSource src;
    if (strcmp(argv[i], "--user-catalogue") == 0)
      src = DESIGN_CATALOGUE_USER;
    else if (strcmp(argv[i], "--supplier-catalogue") == 0)
      src = DESIGN_CATALOGUE_SUPPLIER;
    else if (strcmp(argv[i], "--kicad-catalogue") == 0)
      src = DESIGN_CATALOGUE_KICAD;
    else
      continue;
    if (catalogue_count >= MAX_CATALOGUES) {
      fprintf(stderr, "ERROR: at most %u catalogue files may be combined\n",
              (unsigned)MAX_CATALOGUES);
      return 64;
    }
    paths[catalogue_count] = argv[++i];
    sources[catalogue_count] = src;
    names[catalogue_count] = paths[catalogue_count];
    ++catalogue_count;
  }

  Arena arena;
  arena_init(&arena, 65536u);
  PartCatalogue catalogues[MAX_CATALOGUES];
  DesignCatalogueView views[MAX_CATALOGUES];
  memset(catalogues, 0, sizeof(catalogues));
  memset(views, 0, sizeof(views));
  for (size_t i = 0; i < catalogue_count; ++i) {
    PartCatalogueError parse_error;
    PartCatalogueStatus ps = part_catalogue_parse_file(
        &arena, paths[i], &catalogues[i], &parse_error);
    if (ps != PART_CATALOGUE_OK) {
      fprintf(stderr, "ERROR: catalogue '%s' failed: %s (%s: %s)\n", paths[i],
              part_catalogue_status_name(ps),
              parse_error.field ? parse_error.field : "field",
              parse_error.message ? parse_error.message : "parse error");
      arena_destroy(&arena);
      return 1;
    }
    views[i].catalogue = &catalogues[i];
    views[i].source = sources[i];
    views[i].name = names[i];
    views[i].priority = design_catalogue_default_priority(sources[i]);
  }

  DesignPartQuery query;
  memset(&query, 0, sizeof(query));
  query.part_id = part_id;
  query.kind = kind;
  query.manufacturer = manufacturer;
  query.mpn = mpn;
  query.package = package;
  query.symbol_id = symbol_id;
  query.footprint_id = footprint_id;
  query.model_id = model_id;
  query.text = text_query;
  query.require_symbol =
      cli_option_value(argc, argv, "--require-symbol") != NULL;
  query.require_footprint =
      cli_option_value(argc, argv, "--require-footprint") != NULL;
  query.require_model = cli_option_value(argc, argv, "--require-model") != NULL;
  query.require_verified_identity =
      cli_option_value(argc, argv, "--require-verified") != NULL;

  DesignResolveResult result;
  DesignResolveStatus resolve_status =
      design_resolve_part(&arena, views, catalogue_count, &query, &result);
  KicadAssetRootOptions root_options;
  memset(&root_options, 0, sizeof(root_options));
  root_options.symbol_root = symbol_root;
  root_options.footprint_root = footprint_root;
  root_options.copper_asset_root = copper_asset_root;
  root_options.project_directory = project_directory;
  root_options.symbol_table_path = symbol_table_path;
  root_options.footprint_table_path = footprint_table_path;
  KicadAssetRoots roots;
  KicadAssetDiscoveryStatus discovery =
      kicad_asset_roots_discover(&arena, &root_options, &roots);

  KicadPartAssetResolution asset_result;
  memset(&asset_result, 0, sizeof(asset_result));
  KicadAssetError asset_error;
  bool has_assets = result.best && result.best->part;
  if (has_assets)
    (void)kicad_part_asset_resolve(&arena, result.best->part, &roots,
                                   &asset_result, &asset_error);

  char default_output[CLI_PATH_MAX];
  if (!out_path) {
    if (fs_get_current_directory(default_output, sizeof(default_output)) !=
            FS_OK ||
        fs_path_join(default_output, sizeof(default_output), default_output,
                     "design.json") != FS_OK) {
      arena_destroy(&arena);
      return 1;
    }
    out_path = default_output;
  }
  if (!cli_ensure_parent_directory(out_path)) {
    fprintf(stderr, "ERROR: cannot create output directory for '%s'\n",
            out_path);
    arena_destroy(&arena);
    return 1;
  }

  DesignResolutionJsonInput json_input;
  memset(&json_input, 0, sizeof(json_input));
  json_input.catalogue_path = primary_path;
  json_input.query_kind = kind_text;
  json_input.query_mpn = mpn;
  json_input.query_manufacturer = manufacturer;
  json_input.query_text = text_query;
  json_input.resolution = &result;
  json_input.asset_roots = &roots;
  json_input.assets = has_assets ? &asset_result : NULL;
  FsStatus write_status =
      design_resolution_json_write_file(&json_input, out_path);

  printf("Catalogue resolution: %s\n",
         design_resolve_status_name(resolve_status));
  printf("KiCad asset discovery: %s\n",
         kicad_asset_discovery_status_name(discovery));
  printf(
      "  Symbol root: %s [%s]\n",
      roots.symbol_root ? roots.symbol_root : "LIBRARY TABLE",
      roots.symbol_source
          ? roots.symbol_source
          : (roots.symbol_table_path ? roots.symbol_table_path : "no source"));
  printf("  Footprint root: %s [%s]\n",
         roots.footprint_root ? roots.footprint_root : "LIBRARY TABLE",
         roots.footprint_source
             ? roots.footprint_source
             : (roots.footprint_table_path ? roots.footprint_table_path
                                           : "no source"));
  printf("Candidates: %zu\n", result.candidate_count);
  if (result.best && result.best->part) {
    const PartRecord *part = result.best->part;
    printf("Selected: %s  %s  %s\n", part->id ? part->id : "(no id)",
           part->manufacturer ? part->manufacturer : "UNKNOWN",
           part->mpn ? part->mpn : "UNKNOWN");
    printf("  Symbol: %s -> %s\n",
           part->symbol_id ? part->symbol_id : "UNASSIGNED",
           asset_result.symbol_found
               ? (asset_result.symbol_is_suggestion ? "SUGGESTED (not assigned)"
                                                    : "FOUND")
               : "NOT RESOLVED");
    printf("  Footprint: %s -> %s\n",
           part->footprint_id ? part->footprint_id : "UNASSIGNED",
           asset_result.footprint_found ? (asset_result.footprint_is_suggestion
                                               ? "SUGGESTED (not assigned)"
                                               : "FOUND")
                                        : "NOT RESOLVED");
    if (asset_result.suggested_symbol_id)
      printf("  Symbol suggestion (not assigned): %s\n",
             asset_result.suggested_symbol_id);
    if (asset_result.suggested_footprint_filter)
      printf("  KiCad footprint filter: %s\n",
             asset_result.suggested_footprint_filter);
    printf("  Pin mapping: %s\n",
           kicad_pin_map_resolution_name(asset_result.pin_map_resolution));
    if (asset_result.message)
      printf("  Feedback: %s\n", asset_result.message);
  }
  if (write_status != FS_OK) {
    fprintf(stderr, "ERROR: could not write JSON '%s': %s\n", out_path,
            fs_status_name(write_status));
    arena_destroy(&arena);
    return 1;
  }
  printf("Design preview JSON: %s\n", out_path);

  int exit_status;
  if (resolve_status == DESIGN_RESOLVE_NOT_FOUND)
    exit_status = 3;
  else if (resolve_status == DESIGN_RESOLVE_AMBIGUOUS)
    exit_status = 4;
  else if (resolve_status != DESIGN_RESOLVE_OK)
    exit_status = 2;
  else if (!has_assets || !asset_result.symbol_found ||
           !asset_result.footprint_found ||
           !asset_result.explicit_mapping_valid)
    exit_status = 2;
  else
    exit_status = 0;
  arena_destroy(&arena);
  return exit_status;
}

static int command_topology(int argc, char **argv, bool validate_only) {
  if (argc < 5)
    return 64;
  const char *schematic_path = argv[4];
  const char *netlist_path = cli_option_value(argc, argv, "--netlist");
  const char *out_path = cli_option_value(argc, argv, "--out");
  if (!netlist_path) {
    fprintf(stderr,
            "ERROR: --netlist is required for connectivity topology; schematic "
            "geometry alone is not treated as a proven net graph.\n");
    return 64;
  }
  Arena arena;
  SchematicIR schematic;
  SchematicDiag schematic_diag;
  KicadNetlist netlist;
  KicadNetlistDiag netlist_diag;
  CopperTopology topology;
  arena_init(&arena, 65536u);
  SchematicStatus ss =
      schematic_load_kicad(schematic_path, &arena, &schematic, &schematic_diag);
  if (ss != SCHEMATIC_OK) {
    fprintf(stderr, "ERROR: schematic load failed: %s\n",
            schematic_diag.message);
    arena_destroy(&arena);
    return 1;
  }
  KicadNetlistStatus ns =
      kicad_netlist_load(netlist_path, &arena, &netlist, &netlist_diag);
  if (ns != KICAD_NETLIST_OK) {
    fprintf(stderr, "ERROR: netlist load failed: %s\n", netlist_diag.message);
    arena_destroy(&arena);
    return 1;
  }
  CopperTopologyStatus ts =
      copper_topology_build(&arena, &schematic, &netlist, &topology);
  if (ts != COPPER_TOPOLOGY_OK && ts != COPPER_TOPOLOGY_INCOMPLETE) {
    fprintf(stderr, "ERROR: topology build failed: %s\n",
            copper_topology_status_name(ts));
    arena_destroy(&arena);
    return 1;
  }
  printf("Copper topology: %s\n", copper_topology_status_name(ts));
  printf("Components: %zu  Terminals: %zu  Nets: %zu  Connections: %zu  "
         "Issues: %zu\n",
         topology.component_count, topology.terminal_count, topology.net_count,
         topology.connection_count, topology.issue_count);
  for (size_t i = 0; i < topology.component_count; ++i) {
    const CopperTopologyComponent *component = &topology.components[i];
    printf("\n%s  %s  [%s]\n",
           component->reference ? component->reference : "?",
           component->value ? component->value : "",
           component->lib_id ? component->lib_id : "symbol-unresolved");
    for (size_t j = 0; j < component->terminal_count; ++j) {
      const CopperTopologyTerminal *pin =
          &topology.terminals[component->first_terminal + j];
      const char *net_name = pin->net_index == COPPER_TOPOLOGY_NO_NET
                                 ? "UNCONNECTED_OR_NC"
                                 : topology.nets[pin->net_index].name;
      printf("  pin %-6s %-12s -> %s\n", pin->number ? pin->number : "?",
             pin->name ? pin->name : "", net_name ? net_name : "(unnamed)");
    }
  }
  for (size_t i = 0; i < topology.issue_count; ++i)
    printf("WARNING [%s] %s\n", topology.issues[i].code,
           topology.issues[i].message);
  if (out_path) {
    FsStatus ws = copper_topology_json_write_file(&topology, out_path);
    if (ws != FS_OK) {
      fprintf(stderr, "ERROR: topology JSON write failed: %s\n",
              fs_status_name(ws));
      arena_destroy(&arena);
      return 1;
    }
    printf("\nTopology JSON: %s\n", out_path);
  }
  arena_destroy(&arena);
  if (validate_only && ts != COPPER_TOPOLOGY_OK)
    return 2;
  return ts == COPPER_TOPOLOGY_OK ? 0 : 2;
}

static size_t topology_component_index_by_ref(const CopperTopology *topology,
                                              const char *reference) {
  for (size_t i = 0; i < topology->component_count; ++i)
    if (topology->components[i].reference && reference &&
        strcmp(topology->components[i].reference, reference) == 0)
      return i;
  return SIZE_MAX;
}

static bool parse_assignment(const char *text, char *left, size_t left_cap,
                             char *right, size_t right_cap) {
  if (!text || !left || !right || left_cap == 0u || right_cap == 0u)
    return false;
  const char *eq = strchr(text, '=');
  if (!eq || eq == text || !eq[1])
    return false;
  size_t ln = (size_t)(eq - text), rn = strlen(eq + 1);
  if (ln >= left_cap || rn >= right_cap)
    return false;
  memcpy(left, text, ln);
  left[ln] = '\0';
  memcpy(right, eq + 1, rn + 1u);
  return true;
}

static const char *cli_arena_copy(Arena *arena, const char *text) {
  if (!arena || !text)
    return NULL;
  size_t n = strlen(text);
  char *copy = (char *)arena_alloc(arena, n + 1u);
  if (!copy)
    return NULL;
  memcpy(copy, text, n + 1u);
  return copy;
}

static bool parse_source_binding_value(const char *text, char *reference,
                                       size_t reference_cap, char *pin1,
                                       size_t pin1_cap, char *pin2,
                                       size_t pin2_cap, double *value) {
  char rhs[256];
  if (!parse_assignment(text, reference, reference_cap, rhs, sizeof(rhs)))
    return false;
  char *colon = strrchr(rhs, ':');
  if (!colon)
    return false;
  *colon++ = '\0';
  char *comma = strchr(rhs, ',');
  if (!comma)
    return false;
  *comma++ = '\0';
  if (!rhs[0] || !comma[0] || !colon[0])
    return false;
  if (strlen(rhs) >= pin1_cap || strlen(comma) >= pin2_cap)
    return false;
  memcpy(pin1, rhs, strlen(rhs) + 1u);
  memcpy(pin2, comma, strlen(comma) + 1u);
  char *end = NULL;
  *value = strtod(colon, &end);
  return end && *end == '\0' && isfinite(*value);
}

#if COPPER_TRACE
static void cli_mna_trace_callback(void *context,
                                   const CopperTraceEvent *event) {
  (void)context;
  if (event == NULL)
    return;
  if (event->kind == COPPER_TRACE_NEWTON_ITERATION) {
    fprintf(stderr,
            "[MNA][NEWTON] iter=%u residual=%.17g alpha=%.17g max_dV=%.17g "
            "gmin=%.17g source_scale=%.17g status=%d\n",
            event->iteration, event->residual, event->alpha, event->max_delta_v,
            event->gmin_s, event->source_scale, event->status);
  } else if (event->kind == COPPER_TRACE_LINEAR_SOLVE) {
    fprintf(stderr,
            "[MNA][LINEAR] detail=%s residual=%.17g pivot_growth=%.17g "
            "refinements=%u status=%d\n",
            event->detail ? event->detail : "linear solve",
            event->relative_residual, event->pivot_growth,
            event->refinement_steps, event->status);
  }
}
#endif

static int command_engineering_run(int argc, char **argv) {
  if (argc < 5)
    return 64;
  const char *schematic_path = argv[4];
  const char *netlist_path = cli_option_value(argc, argv, "--netlist");
  const char *catalogue_path = cli_option_value(argc, argv, "--catalogue");
  const char *board_path = cli_option_value(argc, argv, "--board");
  const char *rules_path = cli_option_value(argc, argv, "--rules");
  const char *out_path = cli_option_value(argc, argv, "--out");
  const char *report_path = cli_option_value(argc, argv, "--report");
  const char *project_dir = cli_option_value(argc, argv, "--project");
  const char *state_report_arg = cli_option_value(argc, argv, "--state-report");
  bool debug_mna = cli_has_flag(argc, argv, "--debug-mna");
  const char *today_arg = cli_option_value(argc, argv, "--today");
  bool request_placement = cli_has_flag(argc, argv, "--propose-placement");
  bool request_routes = cli_has_flag(argc, argv, "--propose-routes");
  bool request_closure = cli_has_flag(argc, argv, "--route-closure");
  const char *routed_out = cli_option_value(argc, argv, "--routed-out");
  bool request_post_layout_mna =
      request_closure || cli_has_flag(argc, argv, "--post-layout-mna");
  if (request_closure &&
      (!board_path || !rules_path || !routed_out || project_dir ||
       request_placement || request_routes || fs_file_exists(routed_out))) {
    fprintf(stderr,
            "ERROR: closure requires --board, --rules, a fresh --routed-out "
            "and no --project/--propose-*; it writes a standalone preview.\n");
    return 64;
  }
  const char *post_layout_thickness_arg =
      cli_option_value(argc, argv, "--post-layout-copper-thickness-nm");
  const char *post_layout_temperature_arg =
      cli_option_value(argc, argv, "--post-layout-temperature-milli-c");
  const char *post_layout_plating_arg =
      cli_option_value(argc, argv, "--post-layout-plating-thickness-nm");
  G2Nm post_layout_thickness_nm = 0;
  G2Nm post_layout_plating_thickness_nm = 0;
  int32_t post_layout_temperature_milli_c = 20000;
  if ((request_placement || request_routes || request_post_layout_mna) &&
      !board_path) {
    fprintf(stderr,
            "ERROR: placement, routing and post-layout analysis require "
            "--board FILE\n");
    return 64;
  }
  if (request_post_layout_mna &&
      (!post_layout_thickness_arg ||
       !cli_parse_positive_nm(post_layout_thickness_arg,
                              &post_layout_thickness_nm))) {
    fprintf(stderr, "ERROR: --post-layout-mna requires an explicit positive "
                    "--post-layout-copper-thickness-nm N\n");
    return 64;
  }
  if (post_layout_plating_arg &&
      !cli_parse_positive_nm(post_layout_plating_arg,
                             &post_layout_plating_thickness_nm)) {
    fprintf(stderr, "ERROR: --post-layout-plating-thickness-nm must be a "
                    "positive integer nanometre value\n");
    return 64;
  }
  if (post_layout_temperature_arg &&
      !cli_parse_i32(post_layout_temperature_arg,
                     &post_layout_temperature_milli_c)) {
    fprintf(stderr, "ERROR: --post-layout-temperature-milli-c must be a signed "
                    "32-bit integer\n");
    return 64;
  }
  if (!netlist_path || !catalogue_path) {
    fprintf(stderr,
            "ERROR: engineering run requires --netlist and --catalogue; "
            "circuit connectivity and component models are never guessed.\n");
    return 64;
  }
  if (!out_path)
    out_path = "design.json";
  if (!report_path)
    report_path = "engineering_report.txt";

  if (request_closure) {
    char a[FS_PATH_MAX], b[FS_PATH_MAX], c[FS_PATH_MAX];
    if (fs_file_exists(out_path) || fs_file_exists(report_path) ||
        fs_path_absolute(a, sizeof(a), routed_out) != FS_OK ||
        fs_path_absolute(b, sizeof(b), out_path) != FS_OK ||
        fs_path_absolute(c, sizeof(c), report_path) != FS_OK || !strcmp(a, b) ||
        !strcmp(a, c) || !strcmp(b, c)) {
      fprintf(stderr,
              "ERROR: use three distinct fresh closure output paths.\n");
      return 64;
    }
  }
  Arena arena;
  arena_init(&arena, 131072u);
  SchematicIR schematic;
  SchematicDiag schematic_diag;
  KicadNetlist netlist;
  KicadNetlistDiag netlist_diag;
  CopperTopology topology;
  SchematicStatus ss =
      schematic_load_kicad(schematic_path, &arena, &schematic, &schematic_diag);
  if (ss != SCHEMATIC_OK) {
    fprintf(stderr, "ERROR: schematic import failed: %s\n",
            schematic_diag.message);
    arena_destroy(&arena);
    return 1;
  }
  KicadNetlistStatus ns =
      kicad_netlist_load(netlist_path, &arena, &netlist, &netlist_diag);
  if (ns != KICAD_NETLIST_OK) {
    fprintf(stderr, "ERROR: netlist import failed: %s\n", netlist_diag.message);
    arena_destroy(&arena);
    return 1;
  }
  CopperTopologyStatus ts =
      copper_topology_build(&arena, &schematic, &netlist, &topology);
  if (ts != COPPER_TOPOLOGY_OK && ts != COPPER_TOPOLOGY_INCOMPLETE) {
    fprintf(stderr, "ERROR: topology build failed: %s\n",
            copper_topology_status_name(ts));
    arena_destroy(&arena);
    return 1;
  }

  PartCatalogue catalogue;
  PartCatalogueError catalogue_error;
  PartCatalogueStatus pcs = part_catalogue_parse_file(
      &arena, catalogue_path, &catalogue, &catalogue_error);
  if (pcs != PART_CATALOGUE_OK) {
    fprintf(stderr, "ERROR: catalogue load failed: %s (%s)\n",
            part_catalogue_status_name(pcs),
            catalogue_error.message ? catalogue_error.message : "unknown");
    arena_destroy(&arena);
    return 1;
  }
  EngineeringComponentBinding *bindings =
      topology.component_count
          ? (EngineeringComponentBinding *)arena_alloc_array(
                &arena, sizeof(*bindings), topology.component_count)
          : NULL;
  if (topology.component_count && !bindings) {
    arena_destroy(&arena);
    return 1;
  }
  if (bindings)
    memset(bindings, 0, sizeof(*bindings) * topology.component_count);
  for (size_t i = 0; i < topology.component_count; ++i)
    bindings[i].reference = topology.components[i].reference;

  for (int i = 5; i + 1 < argc; ++i) {
    if (strcmp(argv[i], "--part") == 0) {
      char ref[128], id[256];
      if (!parse_assignment(argv[++i], ref, sizeof(ref), id, sizeof(id))) {
        fprintf(stderr, "ERROR: --part must be REF=PART_ID\n");
        arena_destroy(&arena);
        return 64;
      }
      size_t ci = topology_component_index_by_ref(&topology, ref);
      const PartRecord *part = part_catalogue_find(&catalogue, id);
      if (ci == SIZE_MAX || !part) {
        fprintf(stderr,
                "ERROR: component '%s' or catalogue part '%s' was not found\n",
                ref, id);
        arena_destroy(&arena);
        return 2;
      }
      bindings[ci].part = part;
      if (part->kind == PART_KIND_RESISTOR ||
          part->kind == PART_KIND_CAPACITOR ||
          part->kind == PART_KIND_INDUCTOR) {
        if (part->pin_count >= 2u) {
          bindings[ci].pin_count = 2u;
          bindings[ci].pin_numbers[0] = part->pins[0].symbol_pin;
          bindings[ci].pin_numbers[1] = part->pins[1].symbol_pin;
        } else {
          const CopperTopologyComponent *component = &topology.components[ci];
          if (component->terminal_count == 2u) {
            bindings[ci].pin_count = 2u;
            bindings[ci].pin_numbers[0] =
                topology.terminals[component->first_terminal].number;
            bindings[ci].pin_numbers[1] =
                topology.terminals[component->first_terminal + 1u].number;
          }
        }
      }
    } else if (strcmp(argv[i], "--voltage-source") == 0 ||
               strcmp(argv[i], "--current-source") == 0) {
      bool is_voltage = strcmp(argv[i], "--voltage-source") == 0;
      char ref[128], pin1[64], pin2[64];
      double value = 0.0;
      if (!parse_source_binding_value(argv[++i], ref, sizeof(ref), pin1,
                                      sizeof(pin1), pin2, sizeof(pin2),
                                      &value)) {
        fprintf(stderr, "ERROR: source must be REF=PIN1,PIN2:VALUE_SI\n");
        arena_destroy(&arena);
        return 64;
      }
      size_t ci = topology_component_index_by_ref(&topology, ref);
      if (ci == SIZE_MAX) {
        fprintf(stderr, "ERROR: source component '%s' not found in topology\n",
                ref);
        arena_destroy(&arena);
        return 2;
      }
      bindings[ci].has_element_template = true;
      bindings[ci].element_template.kind =
          is_voltage ? CIRCUIT_VOLTAGE_SOURCE : CIRCUIT_CURRENT_SOURCE;
      bindings[ci].element_template.value_si = value;
      bindings[ci].element_template.has_dc_value = true;
      bindings[ci].pin_count = 2u;
      bindings[ci].pin_numbers[0] = cli_arena_copy(&arena, pin1);
      bindings[ci].pin_numbers[1] = cli_arena_copy(&arena, pin2);
      if (!bindings[ci].pin_numbers[0] || !bindings[ci].pin_numbers[1]) {
        arena_destroy(&arena);
        return 1;
      }
    }
  }

  /* A catalogued connector without an explicit MNA element is a physical
   * interface only. Input connectors with a --voltage-source or
   * --current-source template remain electrical sources. */
  for (size_t i = 0u; i < topology.component_count; ++i) {
    if (bindings[i].part && bindings[i].part->kind == PART_KIND_CONNECTOR &&
        !bindings[i].has_element_template)
      bindings[i].physical_only = true;
  }

  Board board = {0};
  BoardDiag board_diag = {0};
  bool has_board = false;
  if (board_path) {
    BoardStatus bs = board_load_kicad(board_path, &arena, &board, &board_diag);
    if (bs != BOARD_OK) {
      fprintf(stderr, "ERROR: board load failed: %s\n", board_diag.message);
      arena_destroy(&arena);
      return 1;
    }
    has_board = true;
  }
  FabRuleSet rules;
  bool has_rules = false;
  if (rules_path) {
    char today[11];
    if (today_arg) {
      if (strlen(today_arg) != 10u) {
        fprintf(stderr, "ERROR: --today must be YYYY-MM-DD\n");
        arena_destroy(&arena);
        return 64;
      }
      memcpy(today, today_arg, 11u);
    } else
      current_date_utc(today);
    FabStatus fs = fab_rules_load(rules_path, &arena, today, 90u, &rules);
    if (fs != FAB_OK) {
      fprintf(stderr, "ERROR: fabrication rules failed validation: %s\n",
              fab_status_name(fs));
      arena_destroy(&arena);
      return 1;
    }
    has_rules = true;
  }

  CopperProject state_project = {0};
  CopperDesignState design_state = {0};
  bool have_design_state = false;
  bool created_candidate_here = false;
  bool candidate_was_already_open = false;
  if (project_dir != NULL) {
    CopperProjectError project_error;
    CopperDesignStateError state_error;
    CopperProjectStatus project_status = copper_project_open(
        &arena, project_dir, &state_project, &project_error);
    if (project_status != COPPER_PROJECT_OK) {
      fprintf(stderr, "ERROR: --project could not be opened: %s (%s)\n",
              copper_project_status_name(project_status),
              project_error.message
                  ? project_error.message
                  : copper_project_status_message(project_status));
      arena_destroy(&arena);
      return 1;
    }
    CopperDesignStateStatus state_status = copper_design_state_open(
        &design_state, &state_project, true, &state_error);
    if (state_status != COPPER_DESIGN_STATE_OK) {
      fprintf(stderr, "ERROR: design-state initialization failed: %s\n",
              state_error.message);
      arena_destroy(&arena);
      return 1;
    }
    have_design_state = true;
    candidate_was_already_open =
        copper_design_state_has_candidate(&design_state);
    if (!candidate_was_already_open) {
      uint64_t candidate_revision = 0u;
      state_status = copper_design_state_create_candidate(
          &design_state, &candidate_revision, &state_error);
      if (state_status != COPPER_DESIGN_STATE_OK) {
        fprintf(stderr, "ERROR: could not create design-state candidate: %s\n",
                state_error.message);
        copper_design_state_close(&design_state);
        arena_destroy(&arena);
        return 1;
      }
      created_candidate_here = true;
      printf("Design-state candidate: R%06llu\n",
             (unsigned long long)candidate_revision);
    } else {
      printf("Using existing design-state candidate: R%06llu\n",
             (unsigned long long)copper_design_state_candidate_revision(
                 &design_state));
    }
  }

  if (debug_mna) {
#if COPPER_TRACE
    copper_trace_set_callback(cli_mna_trace_callback, NULL);
#else
    fprintf(stderr, "[MNA] Trace hooks are disabled in this build; configure "
                    "with -DCOPPER_TRACE=ON to see iteration events. Final "
                    "numeric diagnostics will still be reported.\n");
#endif
  }

  EngineeringLoopOptions options = engineering_loop_default_options();
  options.finding_capacity = 512u;
  if (has_board && request_placement)
    options.run_placement_proposal = true;
  if (has_board && request_routes)
    options.run_router_proposals = true;
  if (has_board && request_post_layout_mna) {
    bool requires_plating_model = request_closure;
    for (size_t pi = 0u; pi < board.pad_count; ++pi) {
      const BoardPad *pad = &board.pads[pi];
      if (pad->net != 0u && pad->type == BOARD_PAD_THRU) {
        requires_plating_model = true;
        break;
      }
    }
    for (size_t vi = 0u; vi < board.via_count && !requires_plating_model; ++vi)
      if (board.vias[vi].net != 0u && board.vias[vi].plated)
        requires_plating_model = true;
    if (requires_plating_model && (post_layout_plating_thickness_nm <= 0 ||
                                   board.rules.board_thickness <= 0)) {
      fprintf(stderr,
              "ERROR: plated through-hole pads/vias require explicit board "
              "thickness and --post-layout-plating-thickness-nm N\n");
      arena_destroy(&arena);
      return 64;
    }
    options.run_post_layout_mna = true;
    options.post_layout_options.physics.temperature_milli_c =
        post_layout_temperature_milli_c;
    options.post_layout_options.physics.barrel_plating_thickness_nm =
        post_layout_plating_thickness_nm;
    size_t copper_layers_configured = 0u;
    for (size_t li = 0u; li < board.layer_count; ++li) {
      BoardLayer layer = board.layers[li].id;
      if (board_layer_is_copper(layer) &&
          (unsigned)layer < (unsigned)BOARD_LAYER_COUNT) {
        options.post_layout_options.physics
            .copper_thickness_nm_by_layer[(unsigned)layer] =
            post_layout_thickness_nm;
        ++copper_layers_configured;
      }
    }
    if (copper_layers_configured == 0u) {
      fprintf(stderr,
              "ERROR: board exposes no copper-layer stackup records for "
              "post-layout resistance extraction\n");
      arena_destroy(&arena);
      return 64;
    }
  }
  const char *route_grid_arg = cli_option_value(argc, argv, "--route-grid-nm");
  const char *trace_width_arg =
      cli_option_value(argc, argv, "--trace-width-nm");
  const char *clearance_arg = cli_option_value(argc, argv, "--clearance-nm");
  const char *edge_clearance_arg =
      cli_option_value(argc, argv, "--edge-clearance-nm");
  if ((route_grid_arg &&
       !cli_parse_positive_nm(route_grid_arg,
                              &options.router_options.grid_pitch_nm)) ||
      (trace_width_arg &&
       !cli_parse_positive_nm(trace_width_arg,
                              &options.router_options.trace_width_nm)) ||
      (clearance_arg &&
       !cli_parse_positive_nm(clearance_arg,
                              &options.router_options.clearance_nm)) ||
      (edge_clearance_arg &&
       !cli_parse_positive_nm(edge_clearance_arg,
                              &options.router_options.edge_clearance_nm))) {
    fprintf(
        stderr,
        "ERROR: route geometry options must be positive integer nanometres\n");
    if (have_design_state) {
      if (created_candidate_here) {
        CopperDesignStateError state_error;
        (void)copper_design_state_reject_candidate(&design_state, &state_error);
      }
      copper_design_state_close(&design_state);
    }
    arena_destroy(&arena);
    return 64;
  }
  if (has_board && has_rules) {
    options.run_dfm = true;
    options.dfm_options.copper_oz_x10 = 10u;
    options.dfm_options.edge_type = cli_option_value(argc, argv, "--edge-type");
    if (!options.dfm_options.edge_type)
      options.dfm_options.edge_type = "routed";
    options.dfm_options.mask_color =
        cli_option_value(argc, argv, "--mask-color");
    if (!options.dfm_options.mask_color)
      options.dfm_options.mask_color = "standard";
    options.dfm_options.check_same_net_clearance = false;
  }
  if (request_closure) {
    CopperRoutePlanOptions *po = &options.closure_router;
    const char *size = cli_option_value(argc, argv, "--via-size-nm"),
               *drill = cli_option_value(argc, argv, "--via-drill-nm");
    const char *drop = cli_option_value(argc, argv, "--max-voltage-delta-v"),
               *loss = cli_option_value(argc, argv, "--max-copper-loss-w");
    const char *passes = cli_option_value(argc, argv, "--route-passes"),
               *budget = cli_option_value(argc, argv, "--max-expansions");
    const char *oz = cli_option_value(argc, argv, "--copper-oz-x10");
    char *end1 = NULL, *end2 = NULL;
    size_t weight = 0;
    options.closure_max_voltage_delta_v = drop ? strtod(drop, &end1) : 0;
    options.closure_max_loss_w = loss ? strtod(loss, &end2) : 0;
    options.closure_passes = 8;
    po->max_total_expanded_nodes = 5000000;
    if (!drop || end1 == drop || *end1 || !loss || end2 == loss || *end2 ||
        !isfinite(options.closure_max_voltage_delta_v) ||
        !isfinite(options.closure_max_loss_w) ||
        options.closure_max_voltage_delta_v <= 0 ||
        options.closure_max_loss_w <= 0 || !size || !drill ||
        !cli_parse_positive_nm(size, &po->via_size_nm) ||
        !cli_parse_positive_nm(drill, &po->via_drill_nm) ||
        po->via_size_nm <= po->via_drill_nm || !oz ||
        !cli_parse_size_value(oz, &weight) || !weight || weight > UINT32_MAX ||
        !route_grid_arg || !trace_width_arg || !clearance_arg ||
        !edge_clearance_arg ||
        (passes && (!cli_parse_size_value(passes, &options.closure_passes) ||
                    !options.closure_passes ||
                    options.closure_passes > COPPER_ROUTE_MAX_TRIALS)) ||
        (budget &&
         (!cli_parse_size_value(budget, &po->max_total_expanded_nodes) ||
          !po->max_total_expanded_nodes)) ||
        board_diag.unmodelled_records ||
        board_diag.unmodelled_geometry_records ||
        board_diag.inexact_rotations || board_diag.unsupported_layers ||
        board.rules.copper_layers != 2) {
      fprintf(stderr, "ERROR: closure needs explicit positive geometry, copper "
                      "weight, via geometry and DC limits; only supported "
                      "2-layer geometry is accepted.\n");
      arena_destroy(&arena);
      return 64;
    }
    options.dfm_options.copper_oz_x10 = (uint32_t)weight;
    po->layer = BOARD_LAYER_F_CU;
    po->two_layer = true;
    po->grid_pitch_nm = options.router_options.grid_pitch_nm;
    po->edge_clearance_nm = options.router_options.edge_clearance_nm;
    po->max_cells_per_route = 1000000;
    po->max_total_route_segments = 250000;
    po->via_cost = 80;
    options.run_route_closure = true;
  }
  EngineeringLoopResult result;
  EngineeringLoopStatus es = engineering_loop_run(
      &arena, &topology, bindings, topology.component_count,
      has_board ? &board : NULL, has_board ? &board_diag : NULL,
      has_rules ? &rules : NULL, &options, &result);
  if (debug_mna)
    copper_trace_set_callback(NULL, NULL);
  if (es != ENGINEERING_LOOP_OK) {
    fprintf(stderr, "ERROR: engineering loop execution failed: %s\n",
            engineering_loop_status_name(es));
    if (have_design_state) {
      if (created_candidate_here) {
        CopperDesignStateError state_error;
        (void)copper_design_state_reject_candidate(&design_state, &state_error);
      }
      copper_design_state_close(&design_state);
    }
    arena_destroy(&arena);
    return 1;
  }
  if (result.post_layout_attempted) {
    printf("Post-layout MNA: %s | status=%s | branches=%zu/%zu | "
           "copper_loss=%.9g W | max_terminal_delta=%.9g V\n",
           result.post_layout.converged ? "CONVERGED" : "NOT CONVERGED",
           copper_pcb_post_layout_status_name(result.post_layout.status),
           result.post_layout.simulated_branch_count,
           result.post_layout.branch_count,
           result.post_layout.total_copper_loss_w,
           result.post_layout.maximum_terminal_voltage_delta_v);
    if (result.post_layout.message != NULL)
      printf("Post-layout detail: %s\n", result.post_layout.message);
  }
  if (request_closure && result.closure_selected) {
    const Board *selected = &result.closure.board;
    if (!cli_write_board_candidate(selected, &arena, routed_out)) {
      fprintf(stderr, "ERROR: cannot publish closure preview.\n");
      arena_destroy(&arena);
      return 2;
    }
    Arena verify;
    arena_init(&verify, 65536);
    Board saved = {0};
    BoardDiag vd = {0};
    CopperConnectivityReport cr = {0};
    bool ok = board_load_kicad(routed_out, &verify, &saved, &vd) == BOARD_OK &&
              saved.track_count == selected->track_count &&
              saved.via_count == selected->via_count &&
              copper_connectivity_analyze(&saved, NULL, &verify, NULL, &cr) ==
                  COPPER_CONNECTIVITY_OK;
    if (ok) {
      for (size_t i = 0; i < cr.count; ++i) {
        const CopperNetConnectivity *x = &cr.nets[i];
        if (x->status != REPORT_PASS &&
            (x->pad_count >= 2 || x->orphan_conductor_components ||
             x->status == REPORT_INVALID_INPUT || x->status == REPORT_FAIL))
          ok = false;
      }
      if (cr.unknown_net_object_count)
        ok = false;
    }
    if (ok) {
      CopperReport dfm;
      report_init(&dfm, &verify, options.dfm_finding_capacity);
      CopperPcbPostLayoutResult post;
      ok = dfm_check_board(&saved, &vd, &rules, &options.dfm_options, &verify,
                           &dfm) == DFM_OK &&
           !dfm.fail_count && !dfm.invalid_input_count &&
           copper_pcb_post_layout_solve(
               &verify, &saved, &topology, bindings, topology.component_count,
               &result.circuit, &result.operating_point, result.net_nodes,
               result.net_node_count, &options.post_layout_options,
               &post) == COPPER_PCB_POST_LAYOUT_OK &&
           post.converged && post.has_terminal_voltage_delta &&
           post.total_copper_loss_w <= options.closure_max_loss_w &&
           post.maximum_terminal_voltage_delta_v <=
               options.closure_max_voltage_delta_v;
    }
    arena_destroy(&verify);
    if (!ok) {
      fprintf(
          stderr,
          "ERROR: saved closure preview failed independent "
          "reload/connectivity/DFM/DC validation. Do not use the output.\n");
      arena_destroy(&arena);
      return 2;
    }
    char hash[FS_SHA256_HEX_SIZE];
    if (fs_sha256_file_hex(routed_out, hash) != FS_OK) {
      arena_destroy(&arena);
      return 2;
    }
    printf("CLOSURE PREVIEW: %s\nSHA256: %s\n", routed_out, hash);
  }
  if (request_closure) {
    for (size_t i = 0; i < result.closure.trial_count; ++i) {
      const CopperRouteTrial *t = &result.closure.trials[i];
      printf("CLOSURE TRIAL %zu complete=%s eligible=%s unresolved=%zu "
             "loss=%.9g delta=%.9g\n",
             i, t->complete ? "yes" : "no", t->eligible ? "yes" : "no",
             t->unresolved, t->score.loss_w, t->score.voltage_delta_v);
    }
  }
  if (!cli_ensure_parent_directory(out_path) ||
      !cli_ensure_parent_directory(report_path)) {
    fprintf(stderr, "ERROR: cannot create output directories\n");
    if (have_design_state) {
      if (created_candidate_here) {
        CopperDesignStateError state_error;
        (void)copper_design_state_reject_candidate(&design_state, &state_error);
      }
      copper_design_state_close(&design_state);
    }
    arena_destroy(&arena);
    return 1;
  }
  FsStatus ws = engineering_loop_json_write_file(&topology, &result, out_path);
  if (ws != FS_OK) {
    fprintf(stderr, "ERROR: engineering JSON write failed: %s\n",
            fs_status_name(ws));
    if (have_design_state) {
      if (created_candidate_here) {
        CopperDesignStateError state_error;
        (void)copper_design_state_reject_candidate(&design_state, &state_error);
      }
      copper_design_state_close(&design_state);
    }
    arena_destroy(&arena);
    return 1;
  }
  size_t report_length = 0;
  char *report = engineering_loop_report_to_text(&result, &report_length);
  if (!report) {
    if (have_design_state) {
      if (created_candidate_here) {
        CopperDesignStateError state_error;
        (void)copper_design_state_reject_candidate(&design_state, &state_error);
      }
      copper_design_state_close(&design_state);
    }
    arena_destroy(&arena);
    return 1;
  }
  ws = fs_write_file_atomic_replace(report_path, report, report_length);
  free(report);
  if (ws != FS_OK) {
    fprintf(stderr, "ERROR: engineering report write failed: %s\n",
            fs_status_name(ws));
    if (have_design_state) {
      if (created_candidate_here) {
        CopperDesignStateError state_error;
        (void)copper_design_state_reject_candidate(&design_state, &state_error);
      }
      copper_design_state_close(&design_state);
    }
    arena_destroy(&arena);
    return 1;
  }

  if (have_design_state) {
    CopperDesignStateEngineeringRun state_run;
    CopperDesignStateError state_error;
    memset(&state_run, 0, sizeof(state_run));
    state_run.schematic_path = schematic_path;
    state_run.netlist_path = netlist_path;
    state_run.catalogue_path = catalogue_path;
    state_run.board_path = board_path;
    state_run.rules_path = rules_path;
    state_run.design_json_path = out_path;
    state_run.engineering_report_path = report_path;
    state_run.topology = &topology;
    state_run.topology_complete = ts == COPPER_TOPOLOGY_OK;
    state_run.result = &result;
    CopperDesignStateStatus capture_status =
        copper_design_state_capture_engineering_run(&design_state, &state_run,
                                                    &state_error);
    if (capture_status != COPPER_DESIGN_STATE_OK) {
      fprintf(stderr,
              "ERROR: engineering results could not be attached to design "
              "state: %s (%s)\n",
              copper_design_state_status_name(capture_status),
              state_error.message);
      if (created_candidate_here) {
        CopperDesignStateError reject_error;
        (void)copper_design_state_reject_candidate(&design_state,
                                                   &reject_error);
      }
      copper_design_state_close(&design_state);
      arena_destroy(&arena);
      return 1;
    }

    CopperDesignStateSnapshot state_snapshot = COPPER_DESIGN_STATE_CANDIDATE;
    uint64_t state_revision =
        copper_design_state_candidate_revision(&design_state);
    if (created_candidate_here) {
      CopperDesignStateStatus commit_status =
          copper_design_state_commit_candidate(&design_state, &state_error);
      if (commit_status != COPPER_DESIGN_STATE_OK) {
        fprintf(stderr, "ERROR: design-state candidate commit failed: %s\n",
                state_error.message);
        copper_design_state_close(&design_state);
        arena_destroy(&arena);
        return 1;
      }
      state_snapshot = COPPER_DESIGN_STATE_COMMITTED;
      state_revision = copper_design_state_committed_revision(&design_state);
    }

    char default_state_report[FS_PATH_MAX];
    char state_report_name[96];
    const char *state_report_path = state_report_arg;
    if (state_report_path == NULL) {
      (void)snprintf(state_report_name, sizeof(state_report_name),
                     "engineering_state_R%06llu.txt",
                     (unsigned long long)state_revision);
      if (fs_path_join(default_state_report, sizeof(default_state_report),
                       state_project.reports_dir, state_report_name) == FS_OK)
        state_report_path = default_state_report;
    }
    if (state_report_path != NULL) {
      CopperDesignStateStatus report_status = copper_design_state_write_report(
          &design_state, state_snapshot, state_report_path, &state_error);
      if (report_status != COPPER_DESIGN_STATE_OK) {
        fprintf(stderr,
                "WARNING: engineering ran and state was saved, but state "
                "report failed: %s\n",
                state_error.message);
      } else {
        printf("Design state: %s revision R%06llu\n",
               state_snapshot == COPPER_DESIGN_STATE_COMMITTED ? "committed"
                                                               : "candidate",
               (unsigned long long)state_revision);
        printf("Design-state report: %s\n", state_report_path);
      }
    }
    CopperDesignStateSummary state_summary;
    if (copper_design_state_get_summary(&design_state, state_snapshot,
                                        &state_summary, &state_error) ==
        COPPER_DESIGN_STATE_OK) {
      printf("State evidence: pass=%zu fail=%zu unverified=%zu stale=%zu | "
             "Manufacturing readiness: %s\n",
             state_summary.evidence_pass_count,
             state_summary.evidence_fail_count,
             state_summary.evidence_unverified_count,
             state_summary.evidence_stale_count,
             state_summary.ready_for_manufacturing ? "YES" : "NO");
    }
    copper_design_state_close(&design_state);
  }

  if (result.simulation_attempted) {
    printf("MNA: status=%s iterations=%u scaled_residual=%.17g "
           "max_delta_v=%.17g gmin_s=%.17g\n",
           mna_status_name(result.simulation_status),
           result.operating_point.iterations,
           result.operating_point.scaled_residual,
           result.operating_point.max_delta_v,
           result.operating_point.gmin_used_s);
  }
  printf("Engineering loop: %s\n", engineering_loop_status_name(result.status));
  printf("Topology: components=%zu nets=%zu terminals=%zu connections=%zu\n",
         topology.component_count, topology.net_count, topology.terminal_count,
         topology.connection_count);
  printf("Circuit: %s; DC simulation: %s\n",
         result.circuit_built ? "built" : "incomplete",
         result.simulation_attempted ? mna_status_name(result.simulation_status)
                                     : "not run");
  printf("Feedback findings: %zu\nDesign ready: %s\n", result.finding_count,
         result.design_ready ? "YES" : "NO");
  printf("Design JSON: %s\nEngineering report: %s\n", out_path, report_path);
  int exit_code = result.status == ENGINEERING_LOOP_OK         ? 0
                  : result.status == ENGINEERING_LOOP_REJECTED ? 2
                                                               : 3;
  arena_destroy(&arena);
  return exit_code;
}

static bool cli_parse_size_value(const char *text, size_t *out) {
  if (!text || !out || !text[0])
    return false;
  char *end = NULL;
  errno = 0;
  unsigned long long value = strtoull(text, &end, 10);
  if (errno == ERANGE || !end || end == text || *end != '\0' ||
      value > SIZE_MAX)
    return false;
  *out = (size_t)value;
  return true;
}

static bool cli_parse_u32_value(const char *text, uint32_t *out) {
  size_t value = 0;
  if (!cli_parse_size_value(text, &value) || value > UINT32_MAX)
    return false;
  *out = (uint32_t)value;
  return true;
}

static bool cli_parse_candidate_id(const char *text, uint64_t *out) {
  if (!text || !out || !text[0])
    return false;
  if (strncmp(text, "0x", 2) == 0 || strncmp(text, "0X", 2) == 0)
    text += 2;
  char *end = NULL;
  errno = 0;
  unsigned long long value = strtoull(text, &end, 16);
  if (errno == ERANGE || !end || end == text || *end != '\0' || value == 0u)
    return false;
  *out = (uint64_t)value;
  return true;
}

static bool cli_load_optimization_inputs(int argc, char **argv, Arena *arena,
                                         Board *board, BoardDiag *diag,
                                         FabRuleSet *rules,
                                         CopperOptOptions *options) {
  const char *rules_path = cli_option_value(argc, argv, "--rules");
  const char *today = cli_option_value(argc, argv, "--today");
  const char *oz_text = cli_option_value(argc, argv, "--copper-oz-x10");
  const char *edge = cli_option_value(argc, argv, "--edge");
  const char *mask = cli_option_value(argc, argv, "--mask-color");
  if (!rules_path || !today || !oz_text || !edge) {
    fprintf(stderr,
            "ERROR: optimization requires --rules, --today, --copper-oz-x10 "
            "and --edge. No fabrication assumptions are inferred.\n");
    return false;
  }
  uint32_t oz = 0;
  if (!cli_parse_u32_value(oz_text, &oz) || oz == 0u ||
      (strcmp(edge, "routed") != 0 && strcmp(edge, "vcut") != 0)) {
    fprintf(stderr, "ERROR: invalid copper weight or edge process. Use integer "
                    "copper-oz-x10 and routed|vcut.\n");
    return false;
  }
  if (mask && strcmp(mask, "standard") != 0 &&
      strcmp(mask, "black_white") != 0) {
    fprintf(stderr, "ERROR: --mask-color must be standard or black_white.\n");
    return false;
  }
  size_t max_age = 3650u;
  const char *age_text = cli_option_value(argc, argv, "--max-rule-age-days");
  if (age_text &&
      (!cli_parse_size_value(age_text, &max_age) || max_age > UINT32_MAX)) {
    fprintf(stderr, "ERROR: invalid --max-rule-age-days value.\n");
    return false;
  }
  const char *board_path = argc > 4 ? argv[4] : NULL;
  if (!board_path ||
      board_load_kicad(board_path, arena, board, diag) != BOARD_OK) {
    fprintf(stderr, "ERROR: could not load PCB board for optimization.\n");
    return false;
  }
  FabStatus fs =
      fab_rules_load(rules_path, arena, today, (uint32_t)max_age, rules);
  if (fs != FAB_OK) {
    fprintf(stderr, "ERROR: fabrication rules could not be loaded: %s\n",
            fab_status_name(fs));
    return false;
  }
  *options = copper_opt_default_options();
  options->dfm_options.copper_oz_x10 = oz;
  options->dfm_options.edge_type = edge;
  options->dfm_options.mask_color = mask;
  options->dfm_options.check_same_net_clearance = false;
  const char *value = cli_option_value(argc, argv, "--step-nm");
  if (value && !cli_parse_positive_nm(value, &options->move_step_nm))
    return false;
  value = cli_option_value(argc, argv, "--component-gap-nm");
  if (value && !cli_parse_positive_nm(value, &options->component_gap_nm))
    return false;
  value = cli_option_value(argc, argv, "--move-edge-clearance-nm");
  if (value && !cli_parse_positive_nm(value, &options->move_edge_clearance_nm))
    return false;
  value = cli_option_value(argc, argv, "--max-candidates");
  if (value && !cli_parse_size_value(value, &options->max_candidates))
    return false;
  options->propose_moves = !cli_has_flag(argc, argv, "--no-moves");
  options->propose_routes = cli_has_flag(argc, argv, "--propose-routes");
  if (options->propose_routes) {
    G2Nm grid = 0, width = 0, clearance = 0, edge_clearance = 0;
    if (!cli_parse_positive_nm(cli_option_value(argc, argv, "--route-grid-nm"),
                               &grid) ||
        !cli_parse_positive_nm(cli_option_value(argc, argv, "--trace-width-nm"),
                               &width) ||
        !cli_parse_positive_nm(cli_option_value(argc, argv, "--clearance-nm"),
                               &clearance) ||
        !cli_parse_positive_nm(
            cli_option_value(argc, argv, "--route-edge-clearance-nm"),
            &edge_clearance)) {
      fprintf(
          stderr,
          "ERROR: route proposals require --route-grid-nm, --trace-width-nm, "
          "--clearance-nm and --route-edge-clearance-nm.\n");
      return false;
    }
    options->router_options.layer = BOARD_LAYER_F_CU;
    options->router_options.grid_pitch_nm = grid;
    options->router_options.trace_width_nm = width;
    options->router_options.clearance_nm = clearance;
    options->router_options.edge_clearance_nm = edge_clearance;
    options->router_options.max_cells = 1000000u;
  }
  return true;
}

static int command_optimize_evaluate(int argc, char **argv) {
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardDiag diag;
  FabRuleSet rules;
  CopperOptOptions options;
  memset(&board, 0, sizeof(board));
  memset(&diag, 0, sizeof(diag));
  memset(&rules, 0, sizeof(rules));
  if (!cli_load_optimization_inputs(argc, argv, &arena, &board, &diag, &rules,
                                    &options)) {
    arena_destroy(&arena);
    return 64;
  }
  CopperOptEvaluation evaluation;
  CopperOptStatus status =
      copper_opt_evaluate(&arena, &board, &diag, &rules, &options, &evaluation);
  if (status < 0) {
    fprintf(stderr, "ERROR: optimization evaluation failed: %s\n",
            copper_opt_status_name(status));
    arena_destroy(&arena);
    return 1;
  }
  size_t json_length = 0;
  char *json = copper_opt_evaluation_json(&evaluation, &json_length);
  const char *out_path = cli_option_value(argc, argv, "--out");
  if (!out_path)
    out_path = "optimization.json";
  if (!json || copper_opt_write_json(out_path, json, json_length) != FS_OK) {
    fprintf(stderr, "ERROR: could not write optimization evaluation JSON.\n");
    free(json);
    arena_destroy(&arena);
    return 1;
  }
  printf("Optimization evaluation: %s\n", copper_opt_status_name(status));
  printf("Board: %zu footprints, %zu tracks, HPWL=%llu nm\n",
         board.footprint_count, board.track_count,
         (unsigned long long)evaluation.baseline.hpwl_nm);
  printf("DFM: %zu FAIL, %zu UNVERIFIED; candidates=%zu, eligible=%zu\n",
         evaluation.baseline.dfm_fail_count,
         evaluation.baseline.dfm_unverified_count, evaluation.candidate_count,
         evaluation.eligible_count);
  printf("JSON: %s\n", out_path);
  puts("Decision authority: user/agent. Copper evaluates candidates but does "
       "not choose one.");
  free(json);
  arena_destroy(&arena);
  return 0;
}

static int command_optimize_apply(int argc, char **argv) {
  uint64_t candidate_id = 0;
  if (!cli_parse_candidate_id(cli_option_value(argc, argv, "--candidate-id"),
                              &candidate_id)) {
    fprintf(
        stderr,
        "ERROR: --candidate-id must be a non-zero hexadecimal candidate ID.\n");
    return 64;
  }
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardDiag diag;
  FabRuleSet rules;
  CopperOptOptions options;
  memset(&board, 0, sizeof(board));
  memset(&diag, 0, sizeof(diag));
  memset(&rules, 0, sizeof(rules));
  if (!cli_load_optimization_inputs(argc, argv, &arena, &board, &diag, &rules,
                                    &options)) {
    arena_destroy(&arena);
    return 64;
  }
  CopperOptEvaluation evaluation;
  CopperOptStatus es =
      copper_opt_evaluate(&arena, &board, &diag, &rules, &options, &evaluation);
  if (es < 0) {
    arena_destroy(&arena);
    return 1;
  }
  const CopperOptCandidate *selected = NULL;
  for (size_t i = 0; i < evaluation.candidate_count; ++i)
    if (evaluation.candidates[i].action.candidate_id == candidate_id) {
      selected = &evaluation.candidates[i];
      break;
    }
  if (!selected || !selected->eligible) {
    fprintf(stderr, "ERROR: candidate is unknown, stale or ineligible for this "
                    "board/rules revision.\n");
    arena_destroy(&arena);
    return 2;
  }
  CopperOptApplyResult applied;
  CopperOptStatus as = copper_opt_apply(&arena, &board, &diag, &rules, &options,
                                        &selected->action, &applied);
  if (as != COPPER_OPT_OK) {
    fprintf(stderr, "ERROR: candidate apply rejected: %s\n",
            applied.message ? applied.message : copper_opt_status_name(as));
    arena_destroy(&arena);
    return 2;
  }
  size_t json_length = 0;
  char *json = copper_opt_apply_json(&applied, &json_length);
  const char *out_path = cli_option_value(argc, argv, "--out");
  if (!out_path)
    out_path = "optimization-apply.json";
  if (!json || copper_opt_write_json(out_path, json, json_length) != FS_OK) {
    fprintf(stderr, "ERROR: could not write candidate-board JSON snapshot.\n");
    free(json);
    arena_destroy(&arena);
    return 1;
  }
  printf("Candidate board model generated: %s\n", out_path);
  printf("Tracks added: %zu; HPWL: %llu -> %llu nm\n",
         applied.added_track_count, (unsigned long long)applied.before.hpwl_nm,
         (unsigned long long)applied.after.hpwl_nm);
  puts("The original .kicad_pcb is unchanged; this JSON is an optimizer "
       "candidate snapshot, not a native PCB replacement.");

  const char *project_dir = cli_option_value(argc, argv, "--project");
  if (project_dir != NULL) {
    CopperProject project = {0};
    CopperProjectError project_error;
    CopperDesignState state = {0};
    CopperDesignStateError state_error;
    char state_report[FS_PATH_MAX];
    char filename[96];
    CopperProjectStatus ps =
        copper_project_open(&arena, project_dir, &project, &project_error);
    CopperDesignStateStatus ss =
        ps == COPPER_PROJECT_OK
            ? copper_design_state_open(&state, &project, true, &state_error)
            : COPPER_DESIGN_STATE_ERR_IO;
    uint64_t rev = 0u;
    bool opened_candidate = false;
    if (ss == COPPER_DESIGN_STATE_OK) {
      if (!copper_design_state_has_candidate(&state)) {
        ss = copper_design_state_create_candidate(&state, &rev, &state_error);
        opened_candidate = ss == COPPER_DESIGN_STATE_OK;
      } else {
        rev = copper_design_state_candidate_revision(&state);
      }
    }
    if (ss == COPPER_DESIGN_STATE_OK) {
      char candidate_id_text[32];
      char base_hash[COPPER_OPT_SHA256_HEX_SIZE];
      (void)snprintf(candidate_id_text, sizeof(candidate_id_text), "%016llx",
                     (unsigned long long)selected->action.candidate_id);
      (void)snprintf(base_hash, sizeof(base_hash), "%s",
                     selected->action.base_board_hash);
      CopperDesignEventSpec event;
      memset(&event, 0, sizeof(event));
      event.action = "optimization.candidate_proposed";
      event.actor = "copper";
      event.target = "pcb";
      event.message =
          "Optimizer candidate written as a partial JSON board snapshot; "
          "the native KiCad PCB was not modified.";
      event.before_value = base_hash;
      event.after_value = candidate_id_text;
      event.board_update = false;
      ss = copper_design_state_record_event(&state, &event, &state_error);
    }
    if (ss == COPPER_DESIGN_STATE_OK) {
      (void)snprintf(filename, sizeof(filename), "design_state_R%06llu.txt",
                     (unsigned long long)rev);
      if (fs_path_join(state_report, sizeof(state_report), project.reports_dir,
                       filename) == FS_OK &&
          copper_design_state_write_report(
              &state, COPPER_DESIGN_STATE_CANDIDATE, state_report,
              &state_error) == COPPER_DESIGN_STATE_OK) {
        printf("Design-state report: %s\n", state_report);
      } else {
        fprintf(stderr,
                "WARNING: optimization candidate recorded in state, but state "
                "report could not be written: %s\n",
                state_error.message);
      }
      printf("Design state: candidate R%06llu | candidate 0x%016llx recorded "
             "| uncommitted\n",
             (unsigned long long)rev,
             (unsigned long long)selected->action.candidate_id);
    } else {
      fprintf(stderr,
              "WARNING: candidate JSON written, but Design State recording "
              "failed: %s\n",
              ss == COPPER_DESIGN_STATE_ERR_IO && ps != COPPER_PROJECT_OK
                  ? (project_error.message ? project_error.message
                                           : "project open failed")
                  : state_error.message);
      if (opened_candidate)
        (void)copper_design_state_reject_candidate(&state, NULL);
    }
    if (ss == COPPER_DESIGN_STATE_OK || opened_candidate)
      copper_design_state_close(&state);
  }

  free(json);
  arena_destroy(&arena);
  return 0;
}

static bool cli_optimize_greedy_decision(void *context, size_t iteration,
                                         const CopperOptMetrics *baseline,
                                         const CopperOptCandidate *candidates,
                                         size_t candidate_count,
                                         uint64_t *selected_candidate_id) {
  (void)context;
  (void)iteration;
  if (!baseline || (!candidates && candidate_count != 0u) ||
      !selected_candidate_id)
    return false;
  *selected_candidate_id = 0u;
  const CopperOptCandidate *best = NULL;
  const CopperOptMetrics *best_metrics = baseline;
  for (size_t i = 0u; i < candidate_count; ++i) {
    const CopperOptCandidate *candidate = &candidates[i];
    if (!candidate->eligible ||
        !copper_opt_metrics_preferred(&candidate->metrics, best_metrics))
      continue;
    best = candidate;
    best_metrics = &candidate->metrics;
  }
  if (best)
    *selected_candidate_id = best->action.candidate_id;
  return true;
}

static int command_optimize_run(int argc, char **argv) {
  const char *policy = cli_option_value(argc, argv, "--policy");
  const char *iters_text = cli_option_value(argc, argv, "--iterations");
  size_t iterations = 0;
  if (!policy || strcmp(policy, "greedy") != 0 || !iters_text ||
      !cli_parse_size_value(iters_text, &iterations) || iterations == 0u) {
    fprintf(stderr, "ERROR: optimize run requires --policy greedy and a "
                    "positive --iterations count.\n");
    return 64;
  }
  Arena arena;
  arena_init(&arena, 65536u);
  Board board;
  BoardDiag diag;
  FabRuleSet rules;
  CopperOptOptions options;
  memset(&board, 0, sizeof(board));
  memset(&diag, 0, sizeof(diag));
  memset(&rules, 0, sizeof(rules));
  if (!cli_load_optimization_inputs(argc, argv, &arena, &board, &diag, &rules,
                                    &options)) {
    arena_destroy(&arena);
    return 64;
  }
  options.max_iterations = iterations;
  CopperOptRunResult run;
  CopperOptStatus status =
      copper_opt_run(&arena, &board, &diag, &rules, &options,
                     cli_optimize_greedy_decision, NULL, &run);
  if (status < 0) {
    fprintf(stderr, "ERROR: optimization run failed: %s\n",
            copper_opt_status_name(status));
    arena_destroy(&arena);
    return 1;
  }
  size_t json_length = 0;
  char *json = copper_opt_run_json(&run, &json_length);
  const char *out_path = cli_option_value(argc, argv, "--out");
  if (!out_path)
    out_path = "optimization-run.json";
  if (!json || copper_opt_write_json(out_path, json, json_length) != FS_OK) {
    fprintf(stderr, "ERROR: could not write optimization run JSON.\n");
    free(json);
    arena_destroy(&arena);
    return 1;
  }
  uint64_t initial_hpwl_nm = run.history_count > 0u
                                 ? run.history[0].before.hpwl_nm
                                 : run.final_metrics.hpwl_nm;
  printf("Optimization greedy run: %s\n", copper_opt_status_name(status));
  printf("Actions accepted: %zu/%zu; HPWL: %llu -> %llu nm\n",
         run.accepted_actions, run.max_iterations,
         (unsigned long long)initial_hpwl_nm,
         (unsigned long long)run.final_metrics.hpwl_nm);
  if (run.message)
    printf("Result: %s\n", run.message);
  printf("JSON: %s\n", out_path);
  free(json);
  arena_destroy(&arena);
  return 0;
}

static bool cli_open_project_state(const char *project_dir, Arena *arena,
                                   CopperProject *project,
                                   CopperDesignState *state,
                                   bool create_state) {
  CopperProjectError project_error;
  CopperProjectStatus ps =
      copper_project_open(arena, project_dir, project, &project_error);
  if (ps != COPPER_PROJECT_OK) {
    fprintf(stderr, "ERROR: project open failed: %s (%s)\n",
            copper_project_status_name(ps),
            project_error.message ? project_error.message
                                  : copper_project_status_message(ps));
    return false;
  }
  CopperDesignStateError state_error;
  CopperDesignStateStatus ss =
      copper_design_state_open(state, project, create_state, &state_error);
  if (ss != COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: design state open failed: %s (%s)\n",
            copper_design_state_status_name(ss), state_error.message);
    return false;
  }
  return true;
}

static int command_project_create(int argc, char **argv) {
  if (argc < 5) {
    fprintf(stderr, "ERROR: project create requires <parent-dir> "
                    "<project-name> [--kicad-cli PATH]\n");
    return 64;
  }
  const char *parent_dir = argv[3];
  const char *project_name = argv[4];
  const char *kicad_cli = cli_option_value(argc, argv, "--kicad-cli");
  Arena arena;
  arena_init(&arena, 32768u);
  CopperProjectCreateOptions options;
  CopperProject project;
  CopperProjectError error;
  memset(&options, 0, sizeof(options));
  options.parent_directory = parent_dir;
  options.project_name = project_name;
  options.create_copper_workspace = true;
  options.kicad_cli_path = kicad_cli;
  CopperProjectStatus status =
      copper_project_create(&arena, &options, &project, &error);
  if (status != COPPER_PROJECT_OK) {
    fprintf(stderr, "ERROR: project create failed: %s (%s)\n",
            copper_project_status_name(status),
            error.message ? error.message
                          : copper_project_status_message(status));
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignState state;
  CopperDesignStateError state_error;
  CopperDesignStateStatus state_status =
      copper_design_state_open(&state, &project, true, &state_error);
  if (state_status != COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: design state initialization failed: %s (%s)\n",
            copper_design_state_status_name(state_status), state_error.message);
    arena_destroy(&arena);
    return 1;
  }
  copper_design_state_close(&state);
  printf("Created Copper project: %s\n", project.root_dir);
  printf("State directory: %s\n", project.copper_dir);
  printf("KiCad CLI: %s (%s)\n",
         project.kicad_cli_path ? project.kicad_cli_path : "not configured",
         project.kicad_cli_path ? "available" : "not found");
  arena_destroy(&arena);
  return 0;
}

static int command_project_attach(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "ERROR: project attach requires <project-dir>\n");
    return 64;
  }
  Arena arena;
  arena_init(&arena, 32768u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!cli_open_project_state(argv[3], &arena, &project, &state, true)) {
    arena_destroy(&arena);
    return 1;
  }
  printf("Attached Copper project: %s\n", project.root_dir);
  printf("Design state: %s\n", copper_design_state_manifest_path(&state));
  copper_design_state_close(&state);
  arena_destroy(&arena);
  return 0;
}

static void cli_print_artifact_keys(const CopperDesignState *state,
                                    CopperDesignStateSnapshot snapshot) {
  size_t count = copper_design_state_artifact_count(state, snapshot);
  if (count == 0u)
    return;
  puts("Artifact keys:");
  for (size_t i = 0u; i < count; ++i) {
    CopperArtifactView artifact;
    CopperDesignStateError error;
    if (copper_design_state_artifact_at(state, snapshot, i, &artifact,
                                        &error) == COPPER_DESIGN_STATE_OK)
      printf("  %s [%s]\n", artifact.key ? artifact.key : "(unnamed)",
             copper_artifact_status_name(artifact.status));
  }
}

static int command_project_status(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "ERROR: project status requires <project-dir>\n");
    return 64;
  }
  Arena arena;
  arena_init(&arena, 32768u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!cli_open_project_state(argv[3], &arena, &project, &state, true)) {
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignStateSummary committed_summary;
  CopperDesignStateError error;
  if (copper_design_state_get_summary(&state, COPPER_DESIGN_STATE_COMMITTED,
                                      &committed_summary,
                                      &error) != COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: could not read committed design state: %s\n",
            error.message);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }
  printf("Project: %s\n", project.root_dir);
  printf("KiCad CLI: %s (%s)\n",
         project.kicad_cli_path ? project.kicad_cli_path : "not configured",
         project.kicad_cli_path ? "available" : "not found");
  printf(
      "Committed revision: R%06llu | artifacts=%zu evidence=%zu "
      "(pass=%zu fail=%zu unverified=%zu stale=%zu) | ready=%s\n",
      (unsigned long long)committed_summary.revision,
      committed_summary.artifact_count,
      copper_design_state_evidence_count(&state, COPPER_DESIGN_STATE_COMMITTED),
      committed_summary.evidence_pass_count,
      committed_summary.evidence_fail_count,
      committed_summary.evidence_unverified_count,
      committed_summary.evidence_stale_count,
      committed_summary.ready_for_manufacturing ? "YES" : "NO");
  bool has_candidate = copper_design_state_has_candidate(&state);
  bool manufacturing_ready = committed_summary.ready_for_manufacturing;
  if (has_candidate) {
    CopperDesignStateSummary candidate_summary;
    if (copper_design_state_get_summary(&state, COPPER_DESIGN_STATE_CANDIDATE,
                                        &candidate_summary,
                                        &error) != COPPER_DESIGN_STATE_OK) {
      fprintf(stderr, "ERROR: could not read candidate design state: %s\n",
              error.message);
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 1;
    }
    manufacturing_ready = candidate_summary.ready_for_manufacturing;
    printf("Candidate revision: R%06llu (uncommitted) | artifacts=%zu "
           "evidence=%zu (pass=%zu fail=%zu unverified=%zu stale=%zu)\n",
           (unsigned long long)candidate_summary.revision,
           candidate_summary.artifact_count,
           copper_design_state_evidence_count(&state,
                                              COPPER_DESIGN_STATE_CANDIDATE),
           candidate_summary.evidence_pass_count,
           candidate_summary.evidence_fail_count,
           candidate_summary.evidence_unverified_count,
           candidate_summary.evidence_stale_count);
    cli_print_artifact_keys(&state, COPPER_DESIGN_STATE_CANDIDATE);
  } else {
    puts("Candidate revision: none");
    cli_print_artifact_keys(&state, COPPER_DESIGN_STATE_COMMITTED);
  }
  printf("Manufacturing readiness: %s\n", manufacturing_ready ? "YES" : "NO");
  copper_design_state_close(&state);
  arena_destroy(&arena);
  return 0;
}

static int command_project_report(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "ERROR: project report requires <project-dir> [--snapshot "
                    "committed|candidate] [--out FILE]\n");
    return 64;
  }
  const char *snapshot_arg = cli_option_value(argc, argv, "--snapshot");
  const char *out_path = cli_option_value(argc, argv, "--out");
  CopperDesignStateSnapshot snapshot = COPPER_DESIGN_STATE_COMMITTED;
  if (snapshot_arg != NULL) {
    if (strcmp(snapshot_arg, "committed") == 0)
      snapshot = COPPER_DESIGN_STATE_COMMITTED;
    else if (strcmp(snapshot_arg, "candidate") == 0)
      snapshot = COPPER_DESIGN_STATE_CANDIDATE;
    else {
      fprintf(stderr, "ERROR: --snapshot must be committed or candidate\n");
      return 64;
    }
  }
  Arena arena;
  arena_init(&arena, 65536u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!cli_open_project_state(argv[3], &arena, &project, &state, true)) {
    arena_destroy(&arena);
    return 1;
  }
  if (snapshot == COPPER_DESIGN_STATE_CANDIDATE &&
      !copper_design_state_has_candidate(&state)) {
    fprintf(stderr, "ERROR: project has no uncommitted candidate snapshot\n");
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 1;
  }
  char default_path[FS_PATH_MAX];
  if (out_path == NULL) {
    uint64_t rev = snapshot == COPPER_DESIGN_STATE_CANDIDATE
                       ? copper_design_state_candidate_revision(&state)
                       : copper_design_state_committed_revision(&state);
    char filename[96];
    (void)snprintf(filename, sizeof(filename), "design_state_R%06llu.txt",
                   (unsigned long long)rev);
    if (fs_path_join(default_path, sizeof(default_path), project.reports_dir,
                     filename) != FS_OK) {
      fprintf(stderr, "ERROR: report path exceeds filesystem limit\n");
      copper_design_state_close(&state);
      arena_destroy(&arena);
      return 1;
    }
    out_path = default_path;
  }
  CopperDesignStateError error;
  CopperDesignStateStatus status =
      copper_design_state_write_report(&state, snapshot, out_path, &error);
  copper_design_state_close(&state);
  if (status != COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: project report failed: %s\n", error.message);
    arena_destroy(&arena);
    return 1;
  }
  printf("Design-state report written: %s\n", out_path);
  arena_destroy(&arena);
  return 0;
}

static int command_project_candidate(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "ERROR: project candidate requires create|commit|reject "
                    "[project-dir]\n");
    return 64;
  }
  const char *action = argv[3];
  const char *project_dir = argc >= 5 ? argv[4] : NULL;
  char cwd[FS_PATH_MAX];
  if (project_dir == NULL) {
    if (fs_get_current_directory(cwd, sizeof(cwd)) != FS_OK) {
      fprintf(stderr, "ERROR: cannot determine current directory\n");
      return 1;
    }
    project_dir = cwd;
  }
  Arena arena;
  arena_init(&arena, 32768u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!cli_open_project_state(project_dir, &arena, &project, &state, true)) {
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignStateError error;
  CopperDesignStateStatus status = COPPER_DESIGN_STATE_ERR_ARGUMENT;
  uint64_t rev = 0u;
  if (strcmp(action, "create") == 0) {
    status = copper_design_state_create_candidate(&state, &rev, &error);
    if (status == COPPER_DESIGN_STATE_OK)
      printf("Created candidate revision R%06llu\n", (unsigned long long)rev);
  } else if (strcmp(action, "commit") == 0) {
    status = copper_design_state_commit_candidate(&state, &error);
    if (status == COPPER_DESIGN_STATE_OK) {
      rev = copper_design_state_committed_revision(&state);
      printf("Committed candidate as revision R%06llu\n",
             (unsigned long long)rev);
    }
  } else if (strcmp(action, "reject") == 0) {
    rev = copper_design_state_candidate_revision(&state);
    status = copper_design_state_reject_candidate(&state, &error);
    if (status == COPPER_DESIGN_STATE_OK)
      printf("Rejected candidate revision R%06llu\n", (unsigned long long)rev);
  } else {
    fprintf(stderr, "ERROR: unknown candidate action '%s'\n", action);
    copper_design_state_close(&state);
    arena_destroy(&arena);
    return 64;
  }
  copper_design_state_close(&state);
  arena_destroy(&arena);
  if (status != COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: candidate %s failed: %s\n", action, error.message);
    return 1;
  }
  return 0;
}

static int command_project_refresh(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "ERROR: project refresh requires <project-dir> [--snapshot "
                    "committed|candidate]\n");
    return 64;
  }
  const char *snapshot_arg = cli_option_value(argc, argv, "--snapshot");
  CopperDesignStateSnapshot snapshot = COPPER_DESIGN_STATE_COMMITTED;
  if (snapshot_arg != NULL) {
    if (strcmp(snapshot_arg, "committed") == 0)
      snapshot = COPPER_DESIGN_STATE_COMMITTED;
    else if (strcmp(snapshot_arg, "candidate") == 0)
      snapshot = COPPER_DESIGN_STATE_CANDIDATE;
    else {
      fprintf(stderr, "ERROR: --snapshot must be committed or candidate\n");
      return 64;
    }
  }
  Arena arena;
  arena_init(&arena, 32768u);
  CopperProject project = {0};
  CopperDesignState state = {0};
  if (!cli_open_project_state(argv[3], &arena, &project, &state, true)) {
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignStateError error;
  CopperDesignStateStatus status =
      copper_design_state_refresh_files(&state, snapshot, &error);
  copper_design_state_close(&state);
  arena_destroy(&arena);
  if (status != COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: project refresh failed: %s\n", error.message);
    return 1;
  }
  puts("Refreshed design-state artifact hashes and staleness.");
  return 0;
}

static bool cli_json_escape_alloc(const char *input, char **out) {
  if (!input || !out)
    return false;
  *out = NULL;
  size_t length = strlen(input);
  if (length > (SIZE_MAX - 1u) / 6u)
    return false;
  size_t capacity = length * 6u + 1u;
  char *escaped = (char *)malloc(capacity);
  if (!escaped)
    return false;
  size_t used = 0u;
  static const char hex[] = "0123456789abcdef";
  for (size_t i = 0u; i < length; ++i) {
    unsigned char c = (unsigned char)input[i];
    switch (c) {
    case '"':
      escaped[used++] = '\\';
      escaped[used++] = '"';
      break;
    case '\\':
      escaped[used++] = '\\';
      escaped[used++] = '\\';
      break;
    case '\b':
      escaped[used++] = '\\';
      escaped[used++] = 'b';
      break;
    case '\f':
      escaped[used++] = '\\';
      escaped[used++] = 'f';
      break;
    case '\n':
      escaped[used++] = '\\';
      escaped[used++] = 'n';
      break;
    case '\r':
      escaped[used++] = '\\';
      escaped[used++] = 'r';
      break;
    case '\t':
      escaped[used++] = '\\';
      escaped[used++] = 't';
      break;
    default:
      if (c < 0x20u) {
        escaped[used++] = '\\';
        escaped[used++] = 'u';
        escaped[used++] = '0';
        escaped[used++] = '0';
        escaped[used++] = hex[c >> 4];
        escaped[used++] = hex[c & 0x0fu];
      } else {
        escaped[used++] = (char)c;
      }
      break;
    }
  }
  escaped[used] = '\0';
  *out = escaped;
  return true;
}

typedef struct CliJsonBuffer {
  char *data;
  size_t length;
  size_t capacity;
} CliJsonBuffer;

static bool cli_json_buffer_append(CliJsonBuffer *buffer, const char *text) {
  if (buffer == NULL || text == NULL)
    return false;

  size_t length = strlen(text);

  if (length > SIZE_MAX - buffer->length - 1u)
    return false;

  size_t required = buffer->length + length + 1u;

  if (required > buffer->capacity) {
    size_t capacity = buffer->capacity ? buffer->capacity : 512u;

    while (capacity < required) {
      if (capacity > SIZE_MAX / 2u) {
        capacity = required;
        break;
      }
      capacity *= 2u;
    }

    char *next = (char *)realloc(buffer->data, capacity);
    if (next == NULL)
      return false;

    buffer->data = next;
    buffer->capacity = capacity;
  }

  memcpy(buffer->data + buffer->length, text, length);
  buffer->length += length;
  buffer->data[buffer->length] = '\0';

  return true;
}

static bool cli_json_buffer_append_string(CliJsonBuffer *buffer,
                                          const char *value) {
  char *escaped = NULL;

  if (!buffer || !value || !cli_json_escape_alloc(value, &escaped))
    return false;

  bool ok = cli_json_buffer_append(buffer, "\"") &&
            cli_json_buffer_append(buffer, escaped) &&
            cli_json_buffer_append(buffer, "\"");

  free(escaped);
  return ok;
}

static void cli_json_buffer_destroy(CliJsonBuffer *buffer) {
  if (!buffer)
    return;

  free(buffer->data);
  memset(buffer, 0, sizeof(*buffer));
}

static const char *cli_request_source_kind_name(CopperRequestSourceKind kind) {
  switch (kind) {
  case COPPER_REQUEST_SOURCE_CSV:
    return "csv";
  case COPPER_REQUEST_SOURCE_KICAD_SCHEMATIC:
    return "kicad-schematic";
  case COPPER_REQUEST_SOURCE_KICAD_BOARD:
    return "kicad-board";
  case COPPER_REQUEST_SOURCE_KICAD_PROJECT:
    return "kicad-project";
  case COPPER_REQUEST_SOURCE_KICAD_NETLIST:
    return "kicad-netlist";
  case COPPER_REQUEST_SOURCE_DATASHEET:
    return "datasheet";
  case COPPER_REQUEST_SOURCE_OTHER:
    return "other";
  default:
    return "unknown";
  }
}

static const char *
cli_request_source_status_name(CopperRequestSourceStatus status) {
  switch (status) {
  case COPPER_REQUEST_SOURCE_DECLARED:
    return "declared";
  case COPPER_REQUEST_SOURCE_AVAILABLE:
    return "available";
  case COPPER_REQUEST_SOURCE_UNREADABLE:
    return "unreadable";
  case COPPER_REQUEST_SOURCE_UNSUPPORTED:
    return "unsupported";
  default:
    return "unknown";
  }
}

static int command_new_project(int argc, char **argv) {
  if (argc != 3 || !argv[2] || !argv[2][0]) {
    fprintf(stderr, "ERROR: usage: copper new PROJECT.kicad_sch\n");
    return 64;
  }
  char name[FS_PATH_MAX];
  if (fs_path_basename(name, sizeof(name), argv[2]) != FS_OK) {
    fprintf(stderr, "ERROR: invalid schematic filename.\n");
    return 64;
  }
  static const char extension[] = ".kicad_sch";
  size_t name_length = strlen(name);
  size_t extension_length = sizeof(extension) - 1u;
  if (name_length <= extension_length ||
      strcmp(name + name_length - extension_length, extension) != 0) {
    fprintf(stderr, "ERROR: project filename must end in .kicad_sch.\n");
    return 64;
  }
  name[name_length - extension_length] = '\0';
  char parent[FS_PATH_MAX];
  if (fs_get_current_directory(parent, sizeof(parent)) != FS_OK) {
    fprintf(stderr, "ERROR: cannot determine current directory.\n");
    return 1;
  }
  Arena arena;
  arena_init(&arena, 65536u);
  CopperProjectCreateOptions options;
  CopperProject project = {0};
  CopperProjectError error = {0};
  memset(&options, 0, sizeof(options));
  options.parent_directory = parent;
  options.project_name = name;
  options.create_copper_workspace = true;
  CopperProjectStatus status =
      copper_project_create(&arena, &options, &project, &error);
  if (status != COPPER_PROJECT_OK) {
    fprintf(stderr, "ERROR: project creation failed: %s\n",
            error.message ? error.message
                          : copper_project_status_message(status));
    arena_destroy(&arena);
    return 1;
  }
  CopperDesignState state = {0};
  CopperDesignStateError state_error = {0};
  if (copper_design_state_open(&state, &project, true, &state_error) !=
      COPPER_DESIGN_STATE_OK) {
    fprintf(stderr, "ERROR: could not initialize Design State: %s\n",
            state_error.message);
    arena_destroy(&arena);
    return 1;
  }
  copper_design_state_close(&state);

  char intents_dir[FS_PATH_MAX];
  char build_config[FS_PATH_MAX];
  if (fs_path_join(intents_dir, sizeof(intents_dir), project.copper_dir,
                   "intents") != FS_OK ||
      fs_create_directories(intents_dir) != FS_OK ||
      fs_path_join(build_config, sizeof(build_config), project.copper_dir,
                   "build.json") != FS_OK) {
    fprintf(stderr, "ERROR: could not create project intent/config paths.\n");
    arena_destroy(&arena);
    return 1;
  }
  static const char build_config_template[] =
      "{\n"
      "  \"schema\": \"copper.build-config\",\n"
      "  \"schema_version\": 1,\n"
      "  \"r3_intent\": \".copper/intents/design.r3.json\",\n"
      "  \"board\": {},\n"
      "  \"catalogues\": [],\n"
      "  \"models\": [],\n"
      "  \"require_verified_identity\": false\n"
      "}\n";
  FsStatus write_status = fs_write_file_atomic_exclusive(
      build_config, build_config_template, sizeof(build_config_template) - 1u);
  if (write_status != FS_OK) {
    fprintf(stderr, "ERROR: could not create initial build.json: %s\n",
            fs_status_name(write_status));
    arena_destroy(&arena);
    return 1;
  }
  printf("Created Copper project: %s\n", project.root_dir);
  printf("Edit %s and add a confirmed R3 intent before building.\n",
         build_config);
  arena_destroy(&arena);
  return 0;
}

static int command_design_prompt_capture(int argc, char **argv,
                                         int prompt_index) {
  const char *project_arg = NULL;
  const char *output_arg = NULL;

  const char *source_paths[COPPER_ENGINEERING_REQUEST_MAX_SOURCES];

  size_t source_count = 0u;

  CliJsonBuffer prompt_buffer = {0};
  CliJsonBuffer json = {0};

  CopperEngineeringRequest request;
  CopperEngineeringRequestError request_error = {0};

  bool request_initialized = false;

  char cwd[FS_PATH_MAX];
  char output_path[FS_PATH_MAX];
  char copper_dir[FS_PATH_MAX];
  char derived_dir[FS_PATH_MAX];
  char number_text[32];

  CopperEngineeringRequestStatus request_status;
  FsStatus fs_status;

  memset(&request, 0, sizeof(request));

  /*
   * Parse positional prompt text and recognized options.
   *
   * Options can appear before or after prompt text.
   * Repeated --source arguments are supported.
   */
  bool literal_mode = false;

  for (int i = prompt_index; i < argc; ++i) {
    const char *arg = argv[i];
    const char *option_value = NULL;

    if (arg == NULL || arg[0] == '\0')
      continue;

    if (!literal_mode && strcmp(arg, "--") == 0) {
      literal_mode = true;
      continue;
    }

    if (!literal_mode && (strcmp(arg, "--project") == 0 ||
                          strncmp(arg, "--project=", 10u) == 0)) {

      if (project_arg != NULL) {
        fprintf(stderr, "ERROR: --project may only be specified once.\n");
        goto argument_error;
      }

      if (strcmp(arg, "--project") == 0) {
        if (i + 1 >= argc || !argv[i + 1][0]) {
          fprintf(stderr, "ERROR: --project requires a directory.\n");
          goto argument_error;
        }

        option_value = argv[++i];
      } else {
        option_value = arg + 10u;
      }

      if (!option_value[0]) {
        fprintf(stderr, "ERROR: --project requires a directory.\n");
        goto argument_error;
      }

      project_arg = option_value;
      continue;
    }

    if (!literal_mode &&
        (strcmp(arg, "--out") == 0 || strncmp(arg, "--out=", 6u) == 0)) {

      if (output_arg != NULL) {
        fprintf(stderr, "ERROR: --out may only be specified once.\n");
        goto argument_error;
      }

      if (strcmp(arg, "--out") == 0) {
        if (i + 1 >= argc || !argv[i + 1][0]) {
          fprintf(stderr, "ERROR: --out requires a file path.\n");
          goto argument_error;
        }

        option_value = argv[++i];
      } else {
        option_value = arg + 6u;
      }

      if (!option_value[0]) {
        fprintf(stderr, "ERROR: --out requires a file path.\n");
        goto argument_error;
      }

      output_arg = option_value;
      continue;
    }

    if (!literal_mode &&
        (strcmp(arg, "--source") == 0 || strncmp(arg, "--source=", 9u) == 0)) {

      if (source_count >= COPPER_ENGINEERING_REQUEST_MAX_SOURCES) {
        fprintf(stderr, "ERROR: maximum source count is %u.\n",
                (unsigned)COPPER_ENGINEERING_REQUEST_MAX_SOURCES);
        goto argument_error;
      }

      if (strcmp(arg, "--source") == 0) {
        if (i + 1 >= argc || !argv[i + 1][0]) {
          fprintf(stderr, "ERROR: --source requires a file path.\n");
          goto argument_error;
        }

        option_value = argv[++i];
      } else {
        option_value = arg + 9u;
      }

      if (!option_value[0]) {
        fprintf(stderr, "ERROR: --source requires a file path.\n");
        goto argument_error;
      }

      source_paths[source_count++] = option_value;
      continue;
    }

    /*
     * Reject unknown long options instead of accidentally
     * putting them into the user's engineering prompt.
     */
    if (!literal_mode && arg[0] == '-' && arg[1] == '-') {

      fprintf(stderr, "ERROR: unknown design request option '%s'.\n", arg);
      goto argument_error;
    }

    if (prompt_buffer.length != 0u &&
        !cli_json_buffer_append(&prompt_buffer, " ")) {
      fprintf(stderr, "ERROR: could not allocate prompt buffer.\n");
      goto memory_error;
    }

    if (!cli_json_buffer_append(&prompt_buffer, arg)) {
      fprintf(stderr, "ERROR: could not allocate prompt buffer.\n");
      goto memory_error;
    }
  }

  if (prompt_buffer.length == 0u) {
    fprintf(stderr, "ERROR: design request text is required.\n");
    goto argument_error;
  }

  /*
   * Workspace root:
   *   --project DIR if supplied
   *   otherwise current working directory
   *
   * This does not require a KiCad .kicad_pro file.
   */
  const char *project_root = project_arg;

  if (project_root == NULL) {
    fs_status = fs_get_current_directory(cwd, sizeof(cwd));

    if (fs_status != FS_OK) {
      fprintf(stderr, "ERROR: could not obtain working directory: %s\n",
              fs_status_name(fs_status));
      goto filesystem_error;
    }

    project_root = cwd;
  }

  request_status = copper_engineering_request_init(
      &request, prompt_buffer.data, project_root, &request_error);

  if (request_status != COPPER_REQUEST_OK) {
    fprintf(stderr, "ERROR: request initialization failed: %s\n",
            request_error.message
                ? request_error.message
                : copper_engineering_request_status_name(request_status));

    goto request_error_exit;
  }

  request_initialized = true;

  /*
   * Register the source files.
   *
   * The request module resolves paths relative to project_root,
   * hashes the files and records their detected file formats.
   */
  for (size_t i = 0u; i < source_count; ++i) {
    request_status = copper_engineering_request_add_source(
        &request, source_paths[i], &request_error);

    if (request_status != COPPER_REQUEST_OK) {
      fprintf(stderr, "ERROR: source '%s' could not be registered: %s",
              source_paths[i],
              request_error.message
                  ? request_error.message
                  : copper_engineering_request_status_name(request_status));

      if (request_error.filesystem_code != FS_OK) {
        fprintf(stderr, " (filesystem: %s)",
                fs_status_name(request_error.filesystem_code));
      }

      fputc('\n', stderr);
      goto request_error_exit;
    }
  }

  /*
   * Verify the sources again before serializing.
   * A file changed during intake must not produce a valid request.
   */
  request_status =
      copper_engineering_request_validate(&request, &request_error);

  if (request_status != COPPER_REQUEST_OK) {
    fprintf(stderr, "ERROR: request validation failed: %s\n",
            request_error.message
                ? request_error.message
                : copper_engineering_request_status_name(request_status));

    goto request_error_exit;
  }

  /*
   * Serialize the request.
   *
   * Keep "needs_structuring" for compatibility with the existing
   * draft workflow. This command captures inputs only. It does not
   * claim that circuit inference or validation has happened.
   */
  if (!cli_json_buffer_append(&json, "{\n"
                                     "  \"schema\": ") ||
      !cli_json_buffer_append_string(&json,
                                     COPPER_ENGINEERING_REQUEST_SCHEMA) ||
      !cli_json_buffer_append(&json, ",\n"
                                     "  \"schema_version\": ")) {
    goto json_error;
  }

  (void)snprintf(number_text, sizeof(number_text), "%u",
                 (unsigned)request.schema_version);

  if (!cli_json_buffer_append(&json, number_text) ||
      !cli_json_buffer_append(&json, ",\n"
                                     "  \"status\": \"needs_structuring\",\n"
                                     "  \"structured\": false,\n"
                                     "  \"prompt\": ") ||
      !cli_json_buffer_append_string(&json, request.prompt) ||
      !cli_json_buffer_append(&json, ",\n"
                                     "  \"project_root\": ") ||
      !cli_json_buffer_append_string(&json, request.project_root) ||
      !cli_json_buffer_append(&json, ",\n"
                                     "  \"sources\": [")) {
    goto json_error;
  }

  for (size_t i = 0u; i < request.source_count; ++i) {
    const CopperRequestSource *source = &request.sources[i];

    if (i != 0u && !cli_json_buffer_append(&json, ",")) {
      goto json_error;
    }

    if (!cli_json_buffer_append(&json, "\n    {\n"
                                       "      \"source_id\": ") ||
        !cli_json_buffer_append_string(&json, source->source_id) ||
        !cli_json_buffer_append(&json, ",\n"
                                       "      \"kind\": ") ||
        !cli_json_buffer_append_string(
            &json, cli_request_source_kind_name(source->kind)) ||
        !cli_json_buffer_append(&json, ",\n"
                                       "      \"supplied_path\": ") ||
        !cli_json_buffer_append_string(&json, source->supplied_path) ||
        !cli_json_buffer_append(&json, ",\n"
                                       "      \"resolved_path\": ") ||
        !cli_json_buffer_append_string(&json, source->resolved_path) ||
        !cli_json_buffer_append(&json, ",\n"
                                       "      \"sha256\": ") ||
        !cli_json_buffer_append_string(&json, source->sha256) ||
        !cli_json_buffer_append(&json, ",\n"
                                       "      \"status\": ") ||
        !cli_json_buffer_append_string(
            &json, cli_request_source_status_name(source->status)) ||
        !cli_json_buffer_append(&json, "\n    }")) {
      goto json_error;
    }
  }

  if (!cli_json_buffer_append(&json, "\n  ]\n"
                                     "}\n")) {
    goto json_error;
  }

  /*
   * Resolve output path.
   *
   * Relative --out paths are relative to the workspace root,
   * not the process's incidental current directory.
   */
  if (output_arg != NULL) {
    if (fs_path_is_absolute(output_arg)) {
      fs_status =
          fs_path_absolute(output_path, sizeof(output_path), output_arg);
    } else {
      char joined[FS_PATH_MAX];

      fs_status = fs_path_join(joined, sizeof(joined), request.project_root,
                               output_arg);

      if (fs_status == FS_OK) {
        fs_status = fs_path_absolute(output_path, sizeof(output_path), joined);
      }
    }

    if (fs_status != FS_OK) {
      fprintf(stderr, "ERROR: could not resolve output path: %s\n",
              fs_status_name(fs_status));
      goto filesystem_error;
    }
  } else {
    /*
     * Default:
     *   WORKSPACE/.copper/derived/design_request.draft.json
     */
    if (fs_path_join(copper_dir, sizeof(copper_dir), request.project_root,
                     ".copper") != FS_OK ||
        fs_path_join(derived_dir, sizeof(derived_dir), copper_dir, "derived") !=
            FS_OK) {

      fprintf(stderr, "ERROR: could not construct request output path.\n");
      goto filesystem_error;
    }

    fs_status = fs_create_directories(derived_dir);

    if (fs_status != FS_OK && fs_status != FS_ERR_ALREADY_EXISTS) {

      fprintf(stderr, "ERROR: could not create request output directory: %s\n",
              fs_status_name(fs_status));
      goto filesystem_error;
    }

    if (fs_path_join(output_path, sizeof(output_path), derived_dir,
                     "design_request.draft.json") != FS_OK) {

      fprintf(stderr, "ERROR: request output path is too long.\n");
      goto filesystem_error;
    }
  }

  if (!cli_ensure_parent_directory(output_path)) {
    fprintf(stderr, "ERROR: could not create output parent directory.\n");
    goto filesystem_error;
  }

  fs_status = fs_write_file_atomic_replace(output_path, json.data, json.length);

  if (fs_status != FS_OK) {
    fprintf(stderr, "ERROR: could not save engineering request: %s\n",
            fs_status_name(fs_status));
    goto filesystem_error;
  }

  printf("Saved engineering request: %s\n", output_path);
  printf("Sources registered: %zu\n", request.source_count);
  puts("Status: needs_structuring.");
  puts("No pins, nets or engineering facts have been inferred yet.");

  copper_engineering_request_destroy(&request);
  cli_json_buffer_destroy(&prompt_buffer);
  cli_json_buffer_destroy(&json);
  return 0;

json_error:
  fprintf(stderr, "ERROR: could not serialize engineering request.\n");
  goto cleanup_error;

argument_error:
  fprintf(stderr, "Usage: copper design \"requirements\" "
                  "[--project DIR] [--source FILE]... [--out FILE]\n"
                  "       copper user design prompt \"requirements\" "
                  "[--project DIR] [--source FILE]... [--out FILE]\n");
  goto cleanup_error;

memory_error:
  goto cleanup_error;

filesystem_error:
  goto cleanup_error;

request_error_exit:
  goto cleanup_error;

cleanup_error:
  if (request_initialized)
    copper_engineering_request_destroy(&request);

  cli_json_buffer_destroy(&prompt_buffer);
  cli_json_buffer_destroy(&json);
  return 1;
}

static int command_user_design_prompt(int argc, char **argv) {
  if (argc < 5 || strcmp(argv[2], "design") != 0 ||
      strcmp(argv[3], "prompt") != 0) {

    fprintf(stderr, "ERROR: usage: copper user design prompt "
                    "\"requirements\" [options].\n");

    return 64;
  }

  /* argv[4] is the actual prompt, not argv[3] ("prompt"). */
  return command_design_prompt_capture(argc, argv, 4);
}

static int command_user_reconcile_nc(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "ERROR: reconcile-nc requires BOARD --schematic SCH "
                    "--netlist NET --out PCB\n");
    return 64;
  }
  const char *schematic_path = cli_option_value(argc, argv, "--schematic");
  const char *netlist_path = cli_option_value(argc, argv, "--netlist");
  const char *output_path = cli_option_value(argc, argv, "--out");
  if (!schematic_path || !netlist_path || !output_path) {
    fprintf(stderr,
            "ERROR: reconcile-nc requires --schematic, --netlist and --out.\n");
    return 64;
  }
  return copper_reconcile_nc(argv[3], schematic_path, netlist_path,
                             output_path);
}

static int command_user_oracle_check(int argc, char **argv) {
  const char *erc_path = cli_option_value(argc, argv, "--erc");
  const char *drc_path = cli_option_value(argc, argv, "--drc");
  if (!erc_path || !drc_path) {
    fprintf(
        stderr,
        "ERROR: oracle-check requires --erc ERC.json and --drc DRC.json.\n");
    return 64;
  }
  return copper_check_kicad_reports(
      erc_path, drc_path, cli_has_flag(argc, argv, "--require-parity"));
}

static int command_design_intent(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "ERROR: design intent command requires validate-intent or "
                    "export-json.\n");
    return 64;
  }
  bool export_package = strcmp(argv[2], "export-json") == 0;
  if (!export_package && strcmp(argv[2], "validate-intent") != 0) {
    fprintf(stderr, "ERROR: unknown design intent action '%s'.\n", argv[2]);
    return 64;
  }
  const char *intent_path = cli_option_value(argc, argv, "--intent");
  const char *output_path = cli_option_value(argc, argv, "--out");
  if (!intent_path || (export_package && !output_path)) {
    fprintf(stderr, "ERROR: %s requires --intent FILE.json%s.\n", argv[2],
            export_package ? " and --out FILE.json" : "");
    return 64;
  }
  Arena arena;
  arena_init(&arena, 65536u);
  const unsigned char *bytes = NULL;
  size_t length = 0u;
  CopperR3Intent intent;
  CopperR3Error error;
  memset(&intent, 0, sizeof(intent));
  memset(&error, 0, sizeof(error));
  FsStatus read_status =
      fs_read_file_arena(&arena, intent_path, &bytes, &length);
  if (read_status != FS_OK || length == 0u) {
    fprintf(stderr, "ERROR: could not read non-empty intent '%s': %s\n",
            intent_path, fs_status_name(read_status));
    arena_destroy(&arena);
    return 1;
  }
  CopperR3Status status =
      copper_r3_parse(&arena, (const char *)bytes, length, &intent, &error);
  if (status != COPPER_R3_OK) {
    fprintf(stderr, "INVALID: R3 intent parse failed (%s): %s\n",
            copper_r3_status_name(status),
            error.message ? error.message : "no parser detail");
    arena_destroy(&arena);
    return 1;
  }
  CopperR3Readiness readiness = copper_r3_readiness(&intent);
  printf("R3 intent: %s | requirements=%zu assumptions=%zu constraints=%zu "
         "clarifications=%zu\n",
         copper_r3_readiness_name(readiness), intent.requirement_count,
         intent.assumption_count, intent.constraint_count,
         intent.clarification_count);
  if (!export_package) {
    printf("Source: %s\n", intent_path);
    arena_destroy(&arena);
    return readiness == COPPER_R3_READY ? 0 : 3;
  }
  static const char prefix[] =
      "{\n  \"schema\": \"copper.portable-design-package\",\n"
      "  \"schema_version\": 1,\n"
      "  \"intent_readiness\": \"";
  static const char middle[] = "\",\n  \"r3_intent\": ";
  static const char suffix[] = "\n}\n";
  const char *readiness_name = copper_r3_readiness_name(readiness);
  size_t prefix_len = sizeof(prefix) - 1u;
  size_t readiness_len = strlen(readiness_name);
  size_t middle_len = sizeof(middle) - 1u;
  size_t suffix_len = sizeof(suffix) - 1u;
  if (length >
      SIZE_MAX - prefix_len - readiness_len - middle_len - suffix_len - 1u) {
    arena_destroy(&arena);
    return 1;
  }
  size_t package_len =
      prefix_len + readiness_len + middle_len + length + suffix_len;
  char *package = (char *)malloc(package_len + 1u);
  if (!package) {
    arena_destroy(&arena);
    return 1;
  }
  size_t offset = 0u;
  memcpy(package + offset, prefix, prefix_len);
  offset += prefix_len;
  memcpy(package + offset, readiness_name, readiness_len);
  offset += readiness_len;
  memcpy(package + offset, middle, middle_len);
  offset += middle_len;
  memcpy(package + offset, bytes, length);
  offset += length;
  memcpy(package + offset, suffix, suffix_len);
  offset += suffix_len;
  package[offset] = '\0';
  bool parent_ok = cli_ensure_parent_directory(output_path);
  FsStatus write_status =
      parent_ok
          ? fs_write_file_atomic_replace(output_path, package, package_len)
          : FS_ERR_ARGUMENT;
  free(package);
  arena_destroy(&arena);
  if (write_status != FS_OK) {
    fprintf(stderr, "ERROR: portable design package write failed: %s\n",
            fs_status_name(write_status));
    return 1;
  }
  printf("Portable design package written: %s\n", output_path);
  puts("Package preserves the original R3 intent; it does not certify or "
       "compile it.");
  return 0;
}

static int command_manus_dispatch(int argc, char **argv) {
  char script_path[FS_PATH_MAX];
#ifdef COPPER_SOURCE_DIR
  if (fs_path_join(script_path, sizeof(script_path), COPPER_SOURCE_DIR,
                   "tools/copper_manus_cli.py") != FS_OK) {
    fprintf(stderr, "ERROR: could not resolve Copper Manus CLI helper path.\n");
    return 2;
  }
#else
  char current_dir[FS_PATH_MAX];
  if (fs_get_current_directory(current_dir, sizeof(current_dir)) != FS_OK ||
      fs_path_join(script_path, sizeof(script_path), current_dir,
                   "tools/copper_manus_cli.py") != FS_OK) {
    fprintf(stderr, "ERROR: could not resolve Copper Manus CLI helper path.\n");
    return 2;
  }
#endif
  if (!fs_file_exists(script_path)) {
    fprintf(stderr,
            "ERROR: Copper Manus workflow helper is missing: %s\n"
            "Install tools/copper_manus_cli.py and tools/copper_manus.py.\n",
            script_path);
    return 2;
  }

  /* Forward the user's Copper subcommand without shell interpolation. This
     preserves argument boundaries and keeps secrets out of process arguments. */
  size_t capacity = (size_t)argc + 4u;
  char **child_argv = (char **)calloc(capacity, sizeof(*child_argv));
  if (child_argv == NULL) {
    fprintf(stderr, "ERROR: out of memory starting Copper Manus workflow.\n");
    return 1;
  }
#ifdef COPPER_PYTHON_EXECUTABLE
  const char *python = COPPER_PYTHON_EXECUTABLE;
  size_t child_count = 0u;
  child_argv[child_count++] = (char *)python;
  child_argv[child_count++] = script_path;
#else
#ifdef _WIN32
  const char *python = "py.exe";
  size_t child_count = 0u;
  child_argv[child_count++] = (char *)python;
  child_argv[child_count++] = "-3";
  child_argv[child_count++] = script_path;
#else
  const char *python = "python3";
  size_t child_count = 0u;
  child_argv[child_count++] = (char *)python;
  child_argv[child_count++] = script_path;
#endif
#endif
  if (argc == 2) {
    child_argv[child_count++] = "--help";
  } else {
    for (int i = 2; i < argc; ++i)
      child_argv[child_count++] = argv[i];
  }
  child_argv[child_count] = NULL;

#ifdef _WIN32
  intptr_t result = _spawnvp(_P_WAIT, python, (const char *const *)child_argv);
  free(child_argv);
  if (result == -1) {
    fprintf(stderr,
            "ERROR: could not start Python Manus workflow. Verify the Python 3 interpreter found by CMake.\n");
    return 2;
  }
  return (int)result;
#else
  pid_t child = fork();
  if (child < 0) {
    free(child_argv);
    fprintf(stderr, "ERROR: could not fork Python Manus workflow process.\n");
    return 2;
  }
  if (child == 0) {
    execvp(python, child_argv);
    fprintf(stderr, "ERROR: could not execute Python Manus workflow (%s).\n",
            python);
    _exit(127);
  }
  int status = 0;
  pid_t waited;
  do {
    waited = waitpid(child, &status, 0);
  } while (waited < 0 && errno == EINTR);
  free(child_argv);
  if (waited < 0) {
    fprintf(stderr, "ERROR: failed waiting for Python Manus workflow.\n");
    return 2;
  }
  if (WIFEXITED(status))
    return WEXITSTATUS(status);
  if (WIFSIGNALED(status))
    return 128 + WTERMSIG(status);
  return 2;
#endif
}

static int command_python_detect(void);

static int command_workflow_dispatch(int argc, char **argv) {
  if (argc < 2)
    return 64;
  if (strcmp(argv[1], "build") == 0)
    return copper_cli_build_command(argc, argv);
  if (strcmp(argv[1], "status") == 0)
    return copper_cli_status_command(argc, argv);
  if (strcmp(argv[1], "report") == 0)
    return copper_cli_report_command(argc, argv);
  if (strcmp(argv[1], "debug") == 0)
    return copper_cli_debug_command(argc, argv);
  if (strcmp(argv[1], "check") == 0)
    return copper_cli_check_command(argc, argv);
  if (strcmp(argv[1], "explain") == 0)
    return copper_cli_explain_command(argc, argv);
  if (strcmp(argv[1], "python") == 0) {
    if (argc == 3 && strcmp(argv[2], "detect") == 0)
      return command_python_detect();
    fprintf(stderr, "ERROR: use `copper python detect`.\n");
    return 64;
  }
  fprintf(stderr, "ERROR: unsupported workflow command '%s'.\n", argv[1]);
  return 64;
}

static int command_python_detect(void) {
#ifdef _WIN32
  const char *commands[] = {"py -3 --version 2>&1", "python --version 2>&1"};
  FILE *(*open_pipe)(const char *, const char *) = _popen;
  int (*close_pipe)(FILE *) = _pclose;
#else
  const char *commands[] = {"python3 --version 2>&1", "python --version 2>&1"};
  FILE *(*open_pipe)(const char *, const char *) = popen;
  int (*close_pipe)(FILE *) = pclose;
#endif
  for (size_t i = 0u; i < sizeof(commands) / sizeof(commands[0]); ++i) {
    FILE *pipe = open_pipe(commands[i], "r");
    if (!pipe)
      continue;
    char version[256] = {0};
    bool read_ok = fgets(version, sizeof(version), pipe) != NULL;
    int close_status = close_pipe(pipe);
    if (read_ok && close_status == 0) {
      size_t n = strlen(version);
      while (n > 0u && (version[n - 1u] == '\n' || version[n - 1u] == '\r'))
        version[--n] = '\0';
      printf("Python interpreter: %s\n", version);
      return 0;
    }
  }
  fprintf(stderr, "Python interpreter not found on PATH.\n");
  return 2;
}

int main(int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[1], "workbench") == 0) {
    int workbench_status = copper_workbench_dispatch(argc - 1, argv + 1);
    return workbench_status < 0 ? 64 : workbench_status;
  }
  if (argc >= 2 && strcmp(argv[1], "manus") == 0)
    return command_manus_dispatch(argc, argv);
  if (argc < 2 || strcmp(argv[1], "--help") == 0 ||
      strcmp(argv[1], "-h") == 0) {
    print_usage();
    return argc < 2 ? 64 : 0;
  }
  if (strcmp(argv[1], "user") == 0) {
    if (argc < 3) {
      print_usage();
      return 64;
    }
    if (strcmp(argv[2], "board-inspect") == 0) {
      if (argc < 4) {
        fprintf(stderr, "ERROR: board-inspect requires <board.kicad_pcb>\n");
        return 64;
      }
      return command_user_board_inspect(argv[3]);
    }
    if (strcmp(argv[2], "physics") == 0) {
      if (argc < 5 || strcmp(argv[3], "board") != 0) {
        fprintf(stderr, "ERROR: physics requires 'board <board.kicad_pcb>'\n");
        return 64;
      }
      return command_user_physics_board(argc, argv);
    }
    if (strcmp(argv[2], "parts-used") == 0) {
      if (argc < 4) {
        fprintf(stderr, "ERROR: parts-used requires <board.kicad_pcb>\n");
        return 64;
      }
      return command_user_parts_used(argc, argv);
    }
    if (strcmp(argv[2], "dfm-check") == 0) {
      if (argc < 4) {
        fprintf(stderr, "ERROR: dfm-check requires <board.kicad_pcb>\n");
        return 64;
      }
      return command_user_dfm(argc, argv, false);
    }
    if (strcmp(argv[2], "manufacturing-instructions") == 0) {
      if (argc < 4) {
        fprintf(
            stderr,
            "ERROR: manufacturing-instructions requires <board.kicad_pcb>\n");
        return 64;
      }
      return command_user_dfm(argc, argv, true);
    }
    if (strcmp(argv[2], "connectivity") == 0)
      return command_user_connectivity(argc, argv);
    if (strcmp(argv[2], "place-grid") == 0)
      return command_user_place_grid(argc, argv);
    if (strcmp(argv[2], "route") == 0)
      return command_user_route(argc, argv);
    if (strcmp(argv[2], "design") == 0 && argc >= 4 &&
        strcmp(argv[3], "prompt") == 0)
      return command_user_design_prompt(argc, argv);
    if (strcmp(argv[2], "topology") == 0 && argc >= 4 &&
        strcmp(argv[3], "show") == 0)
      return command_topology(argc, argv, false);
    if (strcmp(argv[2], "engineering") == 0 && argc >= 4 &&
        strcmp(argv[3], "run") == 0)
      return command_engineering_run(argc, argv);
    if (strcmp(argv[2], "optimize") == 0 && argc >= 4 &&
        strcmp(argv[3], "evaluate") == 0)
      return command_optimize_evaluate(argc, argv);
    if (strcmp(argv[2], "optimize") == 0 && argc >= 4 &&
        strcmp(argv[3], "apply") == 0)
      return command_optimize_apply(argc, argv);
    if (strcmp(argv[2], "reconcile-nc") == 0)
      return command_user_reconcile_nc(argc, argv);
    if (strcmp(argv[2], "oracle-check") == 0)
      return command_user_oracle_check(argc, argv);
    fprintf(stderr, "ERROR: unknown user subcommand '%s'\n", argv[2]);
    return 64;
  }
  if (strcmp(argv[1], "dev") == 0) {
    if (argc < 5) {
      print_usage();
      return 64;
    }
    if (strcmp(argv[2], "board") == 0 && strcmp(argv[3], "inspect") == 0)
      return command_user_board_inspect(argv[4]);
    if (strcmp(argv[2], "board") == 0 && strcmp(argv[3], "validate") == 0)
      return command_dev_board_validate(argv[4]);
    if (strcmp(argv[2], "rules") == 0 && strcmp(argv[3], "validate") == 0)
      return command_dev_rules_validate(argv[4]);
    if (strcmp(argv[2], "topology") == 0 && strcmp(argv[3], "build") == 0)
      return command_topology(argc, argv, false);
    if (strcmp(argv[2], "topology") == 0 && strcmp(argv[3], "validate") == 0)
      return command_topology(argc, argv, true);
    if (strcmp(argv[2], "engineering") == 0 && strcmp(argv[3], "run") == 0)
      return command_engineering_run(argc, argv);
    if (strcmp(argv[2], "optimize") == 0 && strcmp(argv[3], "evaluate") == 0)
      return command_optimize_evaluate(argc, argv);
    if (strcmp(argv[2], "optimize") == 0 && strcmp(argv[3], "apply") == 0)
      return command_optimize_apply(argc, argv);
    if (strcmp(argv[2], "optimize") == 0 && strcmp(argv[3], "run") == 0)
      return command_optimize_run(argc, argv);
    fprintf(stderr, "ERROR: unknown developer subcommand\n");
    return 64;
  }
  if (strcmp(argv[1], "new") == 0)
    return command_new_project(argc, argv);
  if (strcmp(argv[1], "project") == 0) {
    if (argc < 3) {
      print_usage();
      return 64;
    }
    if (strcmp(argv[2], "create") == 0)
      return command_project_create(argc, argv);
    if (strcmp(argv[2], "attach") == 0)
      return command_project_attach(argc, argv);
    if (strcmp(argv[2], "status") == 0)
      return command_project_status(argc, argv);
    if (strcmp(argv[2], "report") == 0)
      return command_project_report(argc, argv);
    if (strcmp(argv[2], "candidate") == 0)
      return command_project_candidate(argc, argv);
    if (strcmp(argv[2], "refresh") == 0)
      return command_project_refresh(argc, argv);
    fprintf(stderr, "ERROR: unknown project subcommand '%s'\n", argv[2]);
    return 64;
  }
  if (strcmp(argv[1], "design") == 0) {
    if (argc < 3) {
      print_usage();
      return 64;
    }
    if (strcmp(argv[2], "compile") == 0)
      return command_design_compile(argc, argv);
    if (strcmp(argv[2], "import") == 0)
      return command_design_import(argc, argv);
    if (strcmp(argv[2], "resolve-part") == 0)
      return command_design_resolve_part(argc, argv);
    if (strcmp(argv[2], "validate-intent") == 0 ||
        strcmp(argv[2], "export-json") == 0)
      return command_design_intent(argc, argv);
    if (argv[2][0] != '-')
      return command_design_prompt_capture(argc, argv, 2);
    fprintf(stderr, "ERROR: unknown design subcommand '%s'\n", argv[2]);
    return 64;
  }
  if (strcmp(argv[1], "assets") == 0) {
    if (argc < 3) {
      print_usage();
      return 64;
    }
    if (strcmp(argv[2], "context") == 0)
      return command_assets_context(argc, argv);
    if (strcmp(argv[2], "inspect-symbol") == 0) {
      if (argc < 4) {
        fprintf(stderr, "ERROR: inspect-symbol requires <library.kicad_sym>\n");
        return 64;
      }
      return command_inspect_symbol(argv[3], argc >= 5 ? argv[4] : NULL);
    }
    if (strcmp(argv[2], "map-catalogue") == 0)
      return command_assets_map_catalogue(argc, argv);
    if (strcmp(argv[2], "inspect-footprint") == 0) {
      if (argc < 4) {
        fprintf(stderr,
                "ERROR: inspect-footprint requires <footprint.kicad_mod>\n");
        return 64;
      }
      return command_inspect_footprint(argv[3]);
    }
    const char *root = NULL;
    if (!option_value(argc, argv, "--root", &root) || !root || !root[0]) {
      fprintf(stderr, "ERROR: provide --root ASSET_STORE_DIRECTORY\n");
      return 2;
    }
    if (strcmp(argv[2], "import-symbol-library") == 0) {
      if (argc < 5) {
        fprintf(stderr, "ERROR: import-symbol-library requires <nickname> "
                        "<library.kicad_sym> --root DIR\n");
        return 64;
      }
      return command_import_symbols(argv[3], argv[4], root);
    }
    if (strcmp(argv[2], "import-footprint-library") == 0) {
      if (argc < 5) {
        fprintf(stderr, "ERROR: import-footprint-library requires <nickname> "
                        "<library.pretty> --root DIR\n");
        return 64;
      }
      return command_import_footprints(argv[3], argv[4], root);
    }
    if (strcmp(argv[2], "import-kicad") == 0) {
      if (argc < 5) {
        fprintf(stderr, "ERROR: import-kicad requires <symbols-dir> "
                        "<footprints-dir> --root DIR\n");
        return 64;
      }
      return command_import_kicad(argv[3], argv[4], root);
    }
    fprintf(stderr, "ERROR: unknown assets subcommand '%s'\n", argv[2]);
    return 64;
  }
  if (strcmp(argv[1], "catalogue") == 0) {
    if (argc < 3) {
      print_usage();
      return 64;
    }
    if (strcmp(argv[2], "create") == 0) {
      if (argc < 4) {
        fprintf(stderr, "ERROR: catalogue create requires <file.parts>\n");
        return 64;
      }
      return command_catalogue_create(argv[3]);
    }
    if (strcmp(argv[2], "validate") == 0) {
      if (argc < 4) {
        fprintf(stderr, "ERROR: catalogue validate requires <file.parts>\n");
        return 64;
      }
      return command_catalogue_validate(argc, argv);
    }
    if (strcmp(argv[2], "install") == 0) {
      if (argc < 4) {
        fprintf(stderr, "ERROR: catalogue install requires <file.parts>\n");
        return 64;
      }
      return command_catalogue_install(argc, argv);
    }
    if (strcmp(argv[2], "list") == 0)
      return command_catalogue_list(argc, argv);
    if (strcmp(argv[2], "resolve") == 0) {
      if (argc < 4) {
        fprintf(stderr, "ERROR: catalogue resolve requires <part-id>\n");
        return 64;
      }
      return command_catalogue_resolve(argc, argv);
    }
    if (strcmp(argv[2], "search") == 0)
      return command_catalogue_search(argc, argv);
    if (strcmp(argv[2], "import-csv") == 0)
      return command_catalogue_import_csv(argc, argv);
    fprintf(stderr, "ERROR: unknown catalogue subcommand '%s'\n", argv[2]);
    return 64;
  }
  if (!strcmp(argv[1], "build") || !strcmp(argv[1], "status") ||
      !strcmp(argv[1], "report") || !strcmp(argv[1], "debug") ||
      !strcmp(argv[1], "check") || !strcmp(argv[1], "explain") ||
      !strcmp(argv[1], "python"))
    return command_workflow_dispatch(argc, argv);
  fprintf(stderr, "ERROR: unknown command '%s'\n", argv[1]);
  print_usage();
  return 64;
}
