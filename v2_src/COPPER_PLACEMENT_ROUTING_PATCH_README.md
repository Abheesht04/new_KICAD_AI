# Copper placement + routing + post-layout workflow patch

This patch targets the uploaded `v2_src` source tree used in the Copper user-testing conversation.
It is a bounded CLI integration patch; it does not replace the router or claim manufacturing readiness.

## Changes

1. Adds `copper user place-grid <board> --out <placed-board>`.
   - Calls the existing deterministic, courtyard-aware first-fit grid placer.
   - Applies footprint positions to the retained KiCad source tree and translates typed pad/courtyard coordinates consistently.
   - Refuses unsupported rotations, unsupported layers, pre-routed boards, zones, vias, or custom pad geometry it cannot safely translate.
   - Writes a distinct output file, reloads it, and verifies footprint position read-back.
   - It is not topology-aware placement or wirelength optimization.

2. Reworks `copper user route` to use the existing `copper_route_plan()` staged planner.
   - Routes higher-fanout nets first, then uses a deterministic span heuristic.
   - Default mode remains all-or-nothing: no output is written if any net fails.
   - `--allow-partial` continues after recoverable per-net failures, saves successful tracks to a distinct preview board, reloads it, and reports connectivity.
   - Incomplete output returns exit code 3. Exit 3 plus an output file means a partial preview exists; it does not mean success or manufacturing readiness.
   - Still single-layer, grid-based A*. No vias, layer switching, rip-up/reroute, or global optimization are added.

3. Updates the KiCad serializer so typed footprint position changes are reflected in each parent footprint's `(at ...)` field while preserving the rest of the retained syntax tree.

4. In engineering CLI bindings, catalogued connectors without explicit voltage/current-source templates are treated as physical-only interfaces. A connector explicitly assigned `--voltage-source` remains an MNA source.

5. Adds regression coverage for route-planner continuation, placement serialization, and the placement/partial-routing CLI workflow.

## Files changed

- `CMakeLists.txt`
- `board.h`
- `board_kicad.c`
- `copper_cli.c`
- `tests/test_board_geometry.c`
- `tests/test_router.c`
- `tests/run_placement_routing_cli.cmake` (new)

## Validation performed in the patch workspace

- CMake Release build succeeded in the Linux validation environment.
- CTest: **47/47 passed**.
- CLI fixture test: placement wrote/reloaded five legalised footprints; partial route wrote/reloaded a preview with 42 straight track segments and three connected nets plus one failed net (exit 3).

This does not substitute for rebuilding with the user's MSVC 2026 toolchain or testing against their actual DuoSense board. Run the Windows build and CTest after applying.

## Apply on Windows

Open PowerShell. Set `$src` to the root of the current Copper source tree (the folder containing `CMakeLists.txt`). Download this patch into Downloads.

```powershell
$ErrorActionPreference = "Stop"
$src = "D:\cJSON-master\Copper_Prototype_Connection_Pass\v2_src"
$patch = Join-Path $env:USERPROFILE "Downloads\copper_placement_routing_physics_loop.patch"

$changed = @(
    "CMakeLists.txt",
    "board.h",
    "board_kicad.c",
    "copper_cli.c",
    "tests\test_board_geometry.c",
    "tests\test_router.c"
)

$backup = Join-Path $src "_backup_placement_routing_patch"
if (Test-Path $backup) { throw "Backup directory already exists: $backup" }
New-Item -ItemType Directory -Path $backup | Out-Null

foreach ($relative in $changed) {
    $from = Join-Path $src $relative
    if (!(Test-Path $from -PathType Leaf)) { throw "Missing source file: $from" }
    $to = Join-Path $backup $relative
    New-Item -ItemType Directory -Force (Split-Path $to -Parent) | Out-Null
    Copy-Item $from $to
}

# Preserve whether the new test already existed (it should not in this target revision).
if (Test-Path (Join-Path $src "tests\run_placement_routing_cli.cmake")) {
    throw "New test file already exists; inspect local changes before applying."
}

 git -C $src apply --check $patch
if ($LASTEXITCODE -ne 0) { throw "Patch does not apply cleanly." }

git -C $src apply $patch
if ($LASTEXITCODE -ne 0) { throw "Patch application failed." }

cmake --build (Join-Path $src "build-vs2026") --config Release --parallel 4
if ($LASTEXITCODE -ne 0) { throw "MSVC Release build failed." }

ctest --test-dir (Join-Path $src "build-vs2026") -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "CTest failed." }
```

If the source folder isn't a Git worktree, `git apply` can still apply a patch in a plain source directory as long as Git is installed. If the `git apply --check` step fails, stop and inspect the version/local edits rather than forcing it.

## Use on the DuoSense candidate

Set the paths explicitly so the current directory does not matter:

```powershell
$exe = "D:\cJSON-master\Copper_Prototype_Connection_Pass\v2_src\build-vs2026\Release\copper.exe"
$project = "D:\Copper_User_Projects\duosense"
$candidate = Join-Path $project ".copper\derived\r4_candidates\R000001\duosense-two-channel-analog-input-conditioner"
$board = Join-Path $candidate "duosense-two-channel-analog-input-conditioner.kicad_pcb"
$routeRoot = Join-Path $project ".copper\derived\routing_preview\R000001"
New-Item -ItemType Directory -Force $routeRoot | Out-Null
$placed = Join-Path $routeRoot "duosense_placed.kicad_pcb"
$routed = Join-Path $routeRoot "duosense_routed_partial_or_complete.kicad_pcb"
```

### A. Placement

```powershell
& $exe user place-grid $board --out $placed --grid-nm 500000 --component-gap-nm 500000 --edge-clearance-nm 500000
$placeExit = $LASTEXITCODE
Write-Host "Placement exit: $placeExit"
```

If placement succeeds, it writes a new board and verifies it by reloading. If it fails because the board contains unsupported geometry or cannot fit the required courtyard gap, keep the original and route the original board instead. The placement is a deterministic first-fit legalization, not an intelligent channel-aware optimizer.

### B. Route (partial preview allowed)

Use `$placed` as the source when placement succeeded; otherwise use `$board`.

```powershell
$routeSource = if (Test-Path $placed) { $placed } else { $board }
& $exe user route $routeSource --out $routed --grid-nm 250000 --trace-width-nm 200000 --clearance-nm 200000 --edge-clearance-nm 200000 --layer F.Cu --allow-partial
$routeExit = $LASTEXITCODE
Write-Host "Router exit: $routeExit"

if (!(Test-Path $routed)) { throw "No routed or partial output was written." }
if ($routeExit -notin @(0,3)) { throw "Non-recoverable routing failure: $routeExit" }
```

- Exit 0: planner completed all requested routes.
- Exit 3 with output file: incomplete partial preview; inspect the per-net statuses and connectivity.
- No output file: no successful tracks could safely be preserved, or a structural/write/read-back failure occurred.

Verify:

```powershell
$report = Join-Path $routeRoot "connectivity.txt"
$json = Join-Path $routeRoot "connectivity.json"
& $exe user connectivity $routed --report $report --json $json
$connExit = $LASTEXITCODE
Write-Host "Connectivity command exit: $connExit"
Get-Content $json -Raw | ConvertFrom-Json | Select-Object -ExpandProperty summary | Format-List
& $exe user board-inspect $routed
```

Open `$routed` in KiCad only after it exists. Never commit or send a partial preview to fabrication.

## Post-layout MNA handoff for DuoSense

Only attempt this after a routed board exists and the connectivity report has been inspected. Export a fresh netlist from the exact matching generated schematic:

```powershell
$kicad = "C:\Program Files\KiCad\9.0\bin\kicad-cli.exe"
$schematic = Join-Path $candidate "duosense-two-channel-analog-input-conditioner.kicad_sch"
$netlist = Join-Path $routeRoot "duosense_fresh_netlist.net"

& $kicad sch export netlist --format kicadsexpr --output $netlist $schematic
if ($LASTEXITCODE -ne 0 -or !(Test-Path $netlist)) { throw "Fresh KiCad netlist export failed." }
```

Then run the existing Copper engineering command with the real part bindings and simulation-only source models:

```powershell
$postLayoutJson = Join-Path $routeRoot "duosense_post_layout_mna.json"
$postLayoutReport = Join-Path $routeRoot "duosense_post_layout_mna.txt"
$catalogue = Join-Path $project ".copper\catalogues\duosense.parts.sx"

& $exe user engineering run $schematic `
    --netlist $netlist `
    --catalogue $catalogue `
    --project $project `
    --board $routed `
    --part J1=sensor_input_2p `
    --voltage-source J1=1,2:1.25 `
    --part R1=sensor_r_1k `
    --part C1=sensor_c_100 `
    --part J3=sensor_output_2p `
    --part J2=sensor_input_2p `
    --voltage-source J2=1,2:2.5 `
    --part R2=sensor_r_4k7 `
    --part C2=sensor_c_100 `
    --part J4=sensor_output_2p `
    --post-layout-mna `
    --post-layout-copper-thickness-nm 35000 `
    --post-layout-plating-thickness-nm 25000 `
    --out $postLayoutJson `
    --report $postLayoutReport

$postExit = $LASTEXITCODE
Write-Host "Post-layout engineering exit: $postExit"
```

**Model assumptions:** 35,000 nm is a nominal 1 oz copper-thickness assumption. 25,000 nm is a provisional plated-hole barrel thickness assumption. They are inputs to the resistive extraction model, not supplier-confirmed stackup values. The generated DuoSense output connectors are physical-only interfaces; J1 and J2 remain explicit ideal DC voltage sources for simulation. This run checks a DC resistive post-layout model; it does not verify AC filter response, signal integrity, thermal behaviour, or manufacturing readiness. Because the output channels are unloaded, the copper voltage drop may be near zero; that is expected and should not be advertised as a loaded performance demonstration.

## Roll back

Restore the backed-up files and remove the new test file:

```powershell
$src = "D:\cJSON-master\Copper_Prototype_Connection_Pass\v2_src"
$backup = Join-Path $src "_backup_placement_routing_patch"
$changed = @("CMakeLists.txt","board.h","board_kicad.c","copper_cli.c","tests\test_board_geometry.c","tests\test_router.c")
foreach ($relative in $changed) {
    Copy-Item (Join-Path $backup $relative) (Join-Path $src $relative) -Force
}
Remove-Item (Join-Path $src "tests\run_placement_routing_cli.cmake") -Force -ErrorAction SilentlyContinue
cmake --build (Join-Path $src "build-vs2026") --config Release --target copper --parallel 4
```

The patch does not alter your existing project/candidate files. All placement, routing, reports and post-layout outputs should be written to new paths.
