# Copper R5 implementation overlay

This archive is a source-tree overlay for the uploaded R4 baseline. It contains only the R5 files and the existing source files modified for R5 integration. It does not include build directories or generated artifacts.

## Apply

1. Make a backup or commit of the current Copper source tree.
2. Extract this archive into the project root, preserving paths and allowing the listed files to overwrite their existing counterparts.
3. Do not copy any `build-*` directories from the working environment; none are included here.

## What's included

- **R5.1:** one-to-one mapping for all 48 entries in `jlcpcb_rules.rules`, grouped into native KiCad project constraints (20), custom-rule candidates (14), Copper DFM-owned checks (2), and artifact-only R6 checks (12).
- **R5.2:** staged `.kicad_pro` and `.kicad_dru` configuration generation, source/output hashes, selected-profile metadata, and optional target KiCad CLI DRC acceptance.
- **R5.3:** rule-level Copper-vs-KiCad differential report with explicit `AGREEMENT`, `FALSE_POSITIVE`, `FALSE_NEGATIVE`, `CRITICAL_FALSE_NEGATIVE`, mismatch, `UNVERIFIED`, and `NOT_APPLICABLE` classifications. Only a proven `EQUIVALENT` mapping with a validated staged configuration contributes to the agreement score.
- **R5.4:** 13 native operating-point SPICE decks plus an optional ngspice differential runner.
- **R5.5:** DFM metamorphic tests, optional Clang libFuzzer targets for IR/SPICE/JSON parsers, and a manifest-driven runner for owner-authorized/licensed board corpora.

## First Windows checks (PowerShell)

Run from the project root after applying the overlay:

```powershell
python .\tools\r5_drc.py validate-mapping `
  --rules .\jlcpcb_rules.rules `
  --mapping .\r5_rule_mapping.json

cmake --build build-vs2026 --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw "Release build failed" }

ctest --test-dir build-vs2026 -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "Release CTest failed" }
```

## R5.2: configure an actual board

Use a board with a matching `.kicad_pro` companion. The generator writes to a separate staging directory and does not modify source files:

```powershell
python .\tools\r5_drc.py configure `
  --board .\path\to\board.kicad_pcb `
  --rules .\jlcpcb_rules.rules `
  --mapping .\r5_rule_mapping.json `
  --out-dir .\build-r5\staged `
  --copper-oz 1 --edge routed --mask-color standard `
  --kicad-cli "C:\Program Files\KiCad\9.0\bin\kicad-cli.exe"
```

Inspect `build-r5\staged\r5_drc_configuration.json`, the generated staged `.kicad_dru`, the staged project and `kicad_drc.json`. An exit code of 0 or 5 is accepted only when KiCad emits a valid DRC report (KiCad uses 5 for a run that found violations). This is a configuration execution check, not proof of semantic equivalence for every rule.

## R5.3: run Copper and compare

Run Copper's DFM command on the staged board, requesting JSON:

```powershell
$board = ".\build-r5\staged\board\board.kicad_pcb"
$manifest = ".\build-r5\staged\r5_drc_configuration.json"
$kicadJson = ".\build-r5\staged\board\kicad_drc.json"

.\build-vs2026\Release\copper.exe user dfm-check $board `
  --rules .\jlcpcb_rules.rules --copper-oz 1 --edge routed `
  --mask-color green --json .\build-r5\copper_dfm.json

python .\tools\r5_drc.py diff `
  --copper-json .\build-r5\copper_dfm.json `
  --kicad-json $kicadJson `
  --rules .\jlcpcb_rules.rules --mapping .\r5_rule_mapping.json `
  --configuration-manifest $manifest `
  --out .\build-r5\drc_differential.json
```

Adjust the staged board path to the board's actual stem directory under the output folder. Use the same fabrication selectors in configure and Copper DFM.

## R5.4: enable ngspice comparison

Configure the existing CMake build with your installed executable, then rebuild and run CTest:

```powershell
cmake -S . -B build-vs2026 `
  -DCOPPER_NGSPICE_EXECUTABLE="C:\Program Files\ngspice\bin\ngspice.exe"
cmake --build build-vs2026 --config Release --parallel
ctest --test-dir build-vs2026 -C Release --output-on-failure
```

The optional `copper_r5_ngspice_differential_suite` writes per-deck error, relative error, maximum relative error, reference status and solver agreement/disagreement. This overlay's local environment did not have ngspice installed, so the external comparison remains to be run on the Windows toolchain.

## R5.5: board corpus and fuzzing

Populate `tests/r5/board_corpus_manifest.example.json` with boards you own or are authorized to test, and accurate source/license/provenance metadata. Then run `tools/r5_corpus.py` using your Release Copper executable and KiCad CLI. The runner stages each board and saves each tool's report.

Fuzzing is optional and requires Clang with libFuzzer. Commands are in `tests/fuzz/README.md`.

## Acceptance boundaries

- Mapping validation and local tests pass, but only one mapping row is currently marked `EQUIVALENT`; most rules are deliberately `PARTIAL_SCOPE` or excluded. Do not interpret the aggregate score as broad DRC coverage.
- Actual KiCad 9.0.6 acceptance of all generated `.kicad_dru` rules still needs to be run on Windows with the target CLI.
- The independent ngspice comparison needs to be run with a real ngspice executable.
- The board corpus has no bundled third-party boards; populate it with eligible designs before claiming corpus-level results.
- The 13-deck electrical oracle currently covers operating point only, not AC/transient/DC sweeps or complete model conformance.

See `docs/R5_IMPLEMENTATION.md` for the mapping inventory, architecture and detailed verification record.
