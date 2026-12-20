# Copper R4-A / R4-B review overlay

Source baseline: `Copper_R4_R5_R9_Review.zip` uploaded 2026-12-03.

This is a changed-files overlay. Extract it into the root of `v2_src`, preserving the directory structure and overwriting only the listed files. Back up your source tree first. No patch application is required.

## Files to integrate

- `tests/fixtures/catalogue_resolution/KICAD_LIBRARY_LICENSE.txt`
- `tests/fixtures/catalogue_resolution/README.md`
- `tests/fixtures/catalogue_resolution/kicad/footprints/Resistor_SMD.pretty/R_0603_1608Metric.kicad_mod`
- `tests/kicad_oracle_report.cmake`
- `tests/run_R4_kicad_acceptance.cmake`
- `tests/test_R4_reproducibility.cmake`
- `tests/test_kicad_oracle_json.cmake`

The following two files are new documentation at the project root:

- `R4_R5_R9_REVIEW_20261203.md`
- `OVERLAY_README.md`

`SHA256SUMS.txt` in this archive covers the overlay payload so the files can be checked after extraction.

## Why the footprint fixture changed

The previous 371-byte test fixture claimed the identity `Resistor_SMD:R_0603_1608Metric` but contained simplified, non-stock geometry. The installed KiCad 9.0.6 footprint provided in the review bundle is now used as the fixture. The R4 reproducibility test verifies representative pad geometry and footprint graphics survive native generation/read-back.

This is a test-fixture correction, not a production footprint resolver workaround.

## Why the oracle classifier changed

The user's KiCad 9.0.6 ERC/DRC JSON has no `included_severities` or `ignored_checks` fields. The acceptance script captures the invocation log and uses `--severity-all` as evidence that severity scope was requested. It separately reports ignored-rule inventory as `UNVERIFIED` when the report does not expose it. Overall coverage is `PARTIAL`, not falsely `PASS`.

The acceptance script also validates generation-manifest schema/hash consistency before invoking KiCad and records evidence hashes for the command logs and generated artifacts.

## Local validation performed on this overlay

- GCC 14.2 Debug: build succeeded; CTest 33/33 passed.
- Clang Debug: build succeeded; CTest 33/33 passed.
- Oracle-script plumbing was run with a mock KiCad CLI and captured sample evidence. This is not a substitute for a native KiCad run.
- Not run here: MSVC against this new overlay, and real KiCad 9.0.6 DRC against the updated footprint fixture.

The user's prior Windows 33/33 run predates these overlay edits. Rebuild and rerun on Windows before accepting this overlay.

## Windows integration and acceptance

From the `v2_src` root after extracting this overlay:

```powershell
cmake --build build-vs2026 --config Debug --parallel
if ($LASTEXITCODE -ne 0) { throw "MSVC build failed" }

ctest --test-dir build-vs2026 -C Debug --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "CTest failed" }
```

Then rerun the real KiCad 9.0.6 acceptance flow in a fresh evidence directory:

```powershell
$kicad = "C:\Program Files\KiCad\9.0\bin\kicad-cli.exe"
$copper = (Resolve-Path ".\build-vs2026\Debug\copper.exe").Path
$project = (Resolve-Path ".\build-vs2026\r4_reproducibility\first\CopperCompilerFixture").Path
$evidence = Join-Path (Get-Location) "build-vs2026\r4-kicad-evidence-002"

if (Test-Path $evidence) { throw "Choose a new evidence directory" }

cmake "-DKICAD_CLI=$kicad" `
      "-DCOPPER_EXE=$copper" `
      "-DPROJECT_DIR=$project" `
      "-DEVIDENCE_DIR=$evidence" `
      -P .\tests\run_R4_kicad_acceptance.cmake

if ($LASTEXITCODE -ne 0) { throw "KiCad acceptance failed" }

Get-Content "$evidence\oracle_summary.json"
Get-Content "$evidence\evidence.txt"
```

Expected fixture behavior: the two unconnected-net errors remain because the fixture is intentionally unrouted. The previous two library-mismatch warnings should disappear if the generated PCB preserves the corrected stock footprint. Do not waive either result without inspecting the new DRC JSON.

## R5-R9 direction

See `R4_R5_R9_REVIEW_20261203.md` for the source-level inventory. In brief:

- R5: normalize Copper and KiCad findings into a per-rule disagreement matrix, with matched rule configurations; extend ngspice, metamorphic tests, corpus and fuzzing.
- R6: implement Gerber RS-274X parsing/read-back and correlate Gerber/Excellon artifacts against the board model.
- R7: evolve single-net/single-layer A* into constraint-driven placement and multi-net/multi-layer routing with vias and rip-up/reroute.
- R8: connect pads, tracks and vias into an electrical graph, then post-layout MNA for IR drop/current/shared return/I²R; keep unsupported effects UNVERIFIED.
- R9: prioritize an import-and-verify pilot workflow for existing KiCad boards, then versioned APIs, catalogue adapters, BOM/placement output and local AI integration.

Initial release target remains Windows x64/MSVC. Cross-platform validation is deliberately not a release gate for the pilot.
