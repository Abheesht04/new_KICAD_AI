# Copper CLI — Batch B / Batch C integration guide

This overlay assumes Batch A is already integrated into your working tree (`copper new`, top-level `copper design`, and `copper_cli_workflow_tests`). It is intentionally an overlay, not a replacement source tree. Do not replace your `copper_cli.c`, `CMakeLists.txt`, or README wholesale.

## What this completes

- **Batch B — deterministic project build:** `.copper/build.json` schema v1; structured R3 intent loading; project/user catalogue loading; KiCad symbol/footprint asset resolution; explicit circuit model templates and terminal ordering; R3 readiness/replay; MNA; typed R3→R4 compile; candidate artifacts and Design State capture.
- **Batch C — persisted inspection and board checking:** `status`, `report`, `debug`, `explain`, and `check` commands. Debug reads the saved candidate state/result; it does not silently run a second solver pass.
- **Miscellaneous integration:** adapter accepts a valid `PARTIAL` pipeline result so unverified findings are retained as candidate qualifications; explicit `engineering_result.json` and compiler-intent artifacts are registered with dependencies; connector KiCad test assets; strict connectivity exit code.

## 1. Copy these overlay files

Copy paths, preserving folders:

```text
copper_cli_workflows.c
copper_cli_workflows.h
examples/copper.build.example.json
tests/test_cli_build_gate.cmake
tests/test_cli_build_e2e.cmake
tests/fixtures/catalogue_resolution/kicad/symbols/Connector_Generic.kicad_sym
tests/fixtures/catalogue_resolution/kicad/footprints/Connector_PinHeader_2.54mm.pretty/PinHeader_1x02_P2.54mm_Vertical.kicad_mod
```

The e2e test also uses the existing `examples/english_voltage_divider.r3.json`, `tests/fixtures/catalogue_resolution/parts.sx`, `Device:R` symbol fixture, resistor footprint fixture and the typed R3→R4 adapter test files. Retain those files from the prior integration.

## 2. `CMakeLists.txt`

### 2.1 Compile the new workflow module

Change the existing executable declaration to:

```cmake
add_executable(copper copper_cli.c copper_cli_workflows.c)
target_link_libraries(copper PRIVATE copper_core)
copper_apply_compile_policy(copper)
```

Do not add `copper_cli_workflows.c` to `COPPER_CORE_SOURCES`: it is CLI orchestration, not core library functionality.

### 2.2 Register the two new CLI integration tests

Add after the Batch A `copper_cli_workflow_tests` registration:

```cmake
add_test(NAME copper_cli_build_gate_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/copper_cli_build_gate
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_build_gate.cmake)

add_test(NAME copper_cli_build_e2e_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/copper_cli_build_e2e
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_build_e2e.cmake)
```

The `copper_r3_kicad_adapter_tests` target should already be registered from the previous typed-adapter integration. Do not register it twice. Confirm that `copper_r3_kicad_adapter.c` is in `COPPER_CORE_SOURCES`.

## 3. `copper_cli.c`

### 3.1 Include the workflow interface

Add alongside the other project/CLI headers:

```c
#include "copper_cli_workflows.h"
```

### 3.2 Help text

Add these lines inside `print_usage()`; keep the Batch A `new` and `design` help lines already present:

```c
puts("  copper build [R3_INTENT.json] [--project DIR] [--config FILE]");
puts("  copper check <board.kicad_pcb>");
puts("  copper status [--project DIR]");
puts("  copper report [--project DIR] [--snapshot candidate|committed] [--out FILE]");
puts("  copper debug [pipeline|parts|topology|circuit|mna|board|connectivity|dfm|physics|all] [--project DIR]");
puts("  copper explain <evidence-key|artifact-key> [--project DIR]");
```

### 3.3 Add the `.copper/build.json` template to Batch A's `command_new`

In `command_new`, after creating `project.copper_dir/intents` and before calling `copper_design_state_open`, add:

```c
char build_config_path[FS_PATH_MAX];
static const char build_config_template[] =
    "{\n"
    "  \"schema\": \"copper.build-config\",\n"
    "  \"schema_version\": 1,\n"
    "  \"r3_intent\": \".copper/intents/design.r3.json\",\n"
    "  \"board\": {\n"
    "    \"width_nm\": null,\n"
    "    \"height_nm\": null,\n"
    "    \"maximum_components\": 64\n"
    "  },\n"
    "  \"catalogues\": [],\n"
    "  \"assets\": {\n"
    "    \"symbol_root\": null,\n"
    "    \"footprint_root\": null,\n"
    "    \"copper_asset_root\": null\n"
    "  },\n"
    "  \"models\": [],\n"
    "  \"require_verified_identity\": false\n"
    "}\n";
if (fs_path_join(build_config_path, sizeof(build_config_path),
                 project.copper_dir, "build.json") != FS_OK ||
    fs_write_file_atomic_exclusive(build_config_path, build_config_template,
                                   sizeof(build_config_template) - 1u) != FS_OK) {
  fprintf(stderr,
          "ERROR: project files exist, but .copper/build.json template could not be created.\n");
  arena_destroy(&arena);
  return 1;
}
```

This is deliberately a **blocked template**: board dimensions, catalogue paths, assets and model templates must be explicitly supplied. No default dimensions or pin order are fabricated.

### 3.4 Add strict exit handling to `command_user_connectivity`

At the end of `command_user_connectivity`, after the report output and before `arena_destroy(&arena)`, use:

```c
bool strict_exit = false;
for (int i = 4; i < argc; ++i)
  if (strcmp(argv[i], "--strict-exit") == 0)
    strict_exit = true;

int exit_code = 0;
if (strict_exit) {
  if (result.fail_count != 0u || result.invalid_input_count != 0u)
    exit_code = 3;
  else if (result.unverified_count != 0u)
    exit_code = 4;
}
arena_destroy(&arena);
return exit_code;
```

Immediately after that function, expose the narrow bridge used by the CLI workflow module:

```c
int copper_cli_user_connectivity_bridge(int argc, char **argv) {
  return command_user_connectivity(argc, argv);
}
```

Do not change the existing non-strict command's exit semantics.

### 3.5 Dispatch Batch B/C commands in `main`

Add these branches after Batch A's `new`/`design` dispatch and before the legacy `project`/`user` branches:

```c
if (strcmp(argv[1], "build") == 0)
  return copper_cli_build_command(argc, argv);
if (strcmp(argv[1], "check") == 0)
  return copper_cli_check_command(argc, argv);
if (strcmp(argv[1], "status") == 0)
  return copper_cli_status_command(argc, argv);
if (strcmp(argv[1], "report") == 0)
  return copper_cli_report_command(argc, argv);
if (strcmp(argv[1], "debug") == 0)
  return copper_cli_debug_command(argc, argv);
if (strcmp(argv[1], "explain") == 0)
  return copper_cli_explain_command(argc, argv);
```

All six functions are declared in `copper_cli_workflows.h`.

## 4. Typed R3→R4 adapter compatibility hunk

In `copper_r3_kicad_adapter.c`, find the guard that rejects the pipeline result. It must accept both `COPPER_DESIGN_PIPELINE_OK` and `COPPER_DESIGN_PIPELINE_PARTIAL` in **both** `pipeline_result->pipeline_status` and `pipeline_result->pipeline.status`, while still requiring:

- `pipeline_executed` and `design_adapted`;
- zero failed R3 requirements/constraints (`fail_count == 0`);
- present/consistent requirement and constraint results;
- complete topology and bindings;
- converged MNA;
- exact resolved symbol/footprint assets and pin/pad mappings.

Use this status condition:

```c
(pipeline_result->pipeline_status != COPPER_DESIGN_PIPELINE_OK &&
 pipeline_result->pipeline_status != COPPER_DESIGN_PIPELINE_PARTIAL) ||
(pipeline_result->pipeline.status != COPPER_DESIGN_PIPELINE_OK &&
 pipeline_result->pipeline.status != COPPER_DESIGN_PIPELINE_PARTIAL)
```

The adapter is not permitted to turn any `FAIL` into `PARTIAL`. The purpose is only to preserve `UNVERIFIED` qualifications after the engineering pipeline actually ran and the R3 functional gates succeeded. Keep the accompanying error text explicit that UNVERIFIED findings remain candidate qualifications.

Update the adapter test assertion to allow both statuses and ensure the duplicated status fields agree:

```c
assert(pipeline_result.pipeline_status == COPPER_DESIGN_PIPELINE_OK ||
       pipeline_result.pipeline_status == COPPER_DESIGN_PIPELINE_PARTIAL);
assert(pipeline_result.pipeline.status == pipeline_result.pipeline_status);
```

The connector symbol and footprint fixture files in this overlay are required by the adapter test's explicit asset checks.

## 5. Build-config example and model rules

Copy `examples/copper.build.example.json` as a starting point only. It demonstrates:

- explicit `width_nm` and `height_nm`;
- project-relative catalogue, symbol and footprint roots;
- a model template identified by `model_id`;
- explicit circuit element type;
- explicit ordered `pins` list;
- explicit `use_intent_value: true`.

`model_id` is an identity selector, not a physical model definition. Copper must not infer resistor/source/transistor semantics or terminal order from a catalogue part ID. Unsupported model kinds are rejected by schema validation. Null board sizes block the build.

## 6. Result semantics

The command sequence is:

```powershell
copper new voltage_divider.kicad_sch
# Add a structured R3 intent at .copper/intents/design.r3.json.
# Edit .copper/build.json with actual board dimensions, catalogue, KiCad roots and model templates.
copper build
copper status
copper debug pipeline
copper debug parts
copper debug topology
copper debug circuit
copper debug mna
copper explain intent.mna.scaled_residual
copper report
copper check voltage_divider/voltage_divider.kicad_pcb
```

`copper design "..."` still captures a raw prompt draft with `needs_structuring`; it does not call Ollama or any LLM and does not fabricate R3 JSON.

`copper build` produces an initial candidate placement and native KiCad files. It performs internal Copper parser read-back, but does **not** claim external KiCad ERC/DRC/parity, routing, physical connectivity, artifact-level DFM or manufacturing readiness. `copper check` is structural board validation plus Copper's physical copper-connectivity check; it is not a KiCad DRC command. A clean structural parse with unrouted nets correctly reports connectivity FAIL.

`copper debug` reads stored Design State artifacts and the persisted `engineering_result.json`; it does not rerun the pipeline to make the output look current.

## 7. Local build/test commands

From the source root in PowerShell:

```powershell
cmake -S . -B build-vs2026 -G "Visual Studio 18 2026" -A x64
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }

cmake --build build-vs2026 --config Debug --target copper copper_r3_kicad_adapter_tests
if ($LASTEXITCODE -ne 0) { throw "Copper CLI/adapter build failed" }

ctest --test-dir build-vs2026 -C Debug -R "copper_cli_workflow_tests|copper_cli_build_gate_tests|copper_cli_build_e2e_tests|copper_r3_kicad_adapter_tests" --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "Copper CLI integration tests failed" }

ctest --test-dir build-vs2026 -C Debug --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "Full Copper CTest suite failed" }
```

## 8. Known unrelated suite issue from this overlay verification

On this isolated GCC/Clang build, all new CLI and adapter tests pass. Full CTest is 29/30. The single failure is the pre-existing assertion at `tests/test_board_geometry.c:319` in `test_arc_arc_crossing_support_circles_unverified`, which expects `g2_arc_arc_intersects(...) == G2_ERR_UNSUPPORTED`. The current geometry implementation handles that case, so the assertion is stale relative to the code. This overlay intentionally does not weaken or rewrite that geometry test. Fix its expected result in your geometry batch separately, then rerun the full suite.

No Windows/MSVC result is claimed for this overlay. The build/test evidence here is from isolated GCC and Clang builds; your MSVC run remains the acceptance gate.
