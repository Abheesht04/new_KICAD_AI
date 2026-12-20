# Copper R5–R9 source audit and integration report

## Scope and baseline

Audited the uploaded `v2_src (6)(1).zip` as the source baseline. The overlay contains only complete replacement files and new files that differ from that baseline. Build output directories are intentionally excluded.

The development remains Windows-first and C17. The added core functionality is C; CMake integrates the native source files and C tests.

## Implemented in this overlay

### R5 — KiCad DRC normalization and differential comparison

- Native C parser for KiCad DRC JSON using Copper's existing `json_extractor`.
- Parses `violations`, `unconnected_items`, and `schematic_parity` separately.
- Preserves finding type, description, comment, layer, exclusion state, affected-item UUIDs/descriptions/positions, ignored-check inventory, and included-severity inventory.
- Converts mm, mils, and inches into integer nanometres through exact scaled-integer parsing.
- Requires the native `drc.v1.json` schema URI; malformed/missing schema metadata is rejected rather than called valid.
- Unknown severities and incomplete scope are retained as `PARTIAL`, not PASS.
- Differential engine only counts a match when mapping equivalence is proven, the effective threshold matches the requested threshold, the staged project hash is verified, and KiCad DRC execution is verified.
- Unverified and not-applicable records are excluded from the agreement denominator. The engine reports critical false negatives separately.

Limit: the differential matcher currently relies on exact object UUID identity or conservative layer/location matching. It is not yet a complete geometry-pair matcher for every KiCad violation class, and the fixture tests are synthetic parser/matcher tests rather than a full real-board corpus.

### R6 — Gerber parser

- Ordered modal operation stream; snapshots polarity, selected aperture, interpolation, transforms, region IDs, and source offsets into each operation.
- Parses common units/format declarations, standard apertures, dark/clear polarity, linear/circular interpolation, D01/D02/D03, regions, selected X2 attributes, and aperture transforms.
- Retains D02 moves in the parser event stream for state reconstruction but documents that D02 deposits no image artwork.
- Invalid transform values, invalid coordinate formats, malformed regions, and content after M02 are rejected or reported.
- Unsupported aperture macros, aperture blocks, and step-repeat are explicitly marked partial/unverified.

Limit: this is not yet a complete Gerber renderer or Boolean dark/clear image compositor. Parser coverage is a documented subset; official Ucamco corpus conformance has not been run.

### R7 — deterministic route planning

- Existing A* now enforces an optional per-call expansion budget.
- Multi-net orchestration uses deterministic priority/net ordering and sorted terminal IDs.
- Successful routes are appended to an arena-owned staged board view; original board tracks are not modified.
- The staged-track append validates all segments before mutation, avoiding partial writes on an invalid later segment.
- Failed and skipped route branches are retained.

Limit: current plan is single-layer and star-topology. It is not a Steiner-tree optimizer and does not implement automatic vias, multilayer routing, differential-pair routing, or rip-up/reroute.

### R8 — physical PCB network

- Builds a graph of exact endpoint nodes and straight-track branches.
- Reuses the existing straight-track resistance interval calculation.
- Creates serial adjacent-layer transitions for plated vias and through-hole pad plating, not an incorrect star connection.
- Requires real geometry/contact evidence; interior crossings without exact junction splitting remain unresolved.
- Missing stackup/material inputs keep electrical parameters incomplete.
- Unsupported arc/zone/custom geometry remains explicitly incomplete.

Limit: this is not yet a complete MNA extraction. It does not yet split interior track intersections, model zone spreading conductance, calculate via/pad plating resistance, or assemble the full conductance matrix. Do not use `complete=false` output as an accepted electrical network.

### R9 — evidence integration

- Captures KiCad DRC error count, severity-scope verification, excluded finding count, and ignored-check inventory in the existing Design State evidence system.
- A known DRC error remains FAIL even when scope is incomplete.
- Scope and exclusion evidence are recorded separately.

Limit: the full R5–R8 pipeline orchestration and all artifact-capture adapters are not implemented here. The R5 capture adapter does not automatically mark the entire pipeline checkpoint PASS.

### Shared board identity

- `BoardPad` now preserves the native pad UUID when KiCad supplies it, with `tstamp` fallback.
- Pad references prioritize native UUID, with composite fallback where applicable.
- Release-test assertions were kept active for tests that otherwise compile with `NDEBUG`.

## Existing-file corrections

- Bounded a catalogue error `snprintf` in `copper_cli_workflows.c` to satisfy GCC 14 `-Wformat-truncation` under `-Werror`, while preserving the diagnostic structure.
- Expanded `COPPER_NO_LIBM_CHECK` coverage to include Gerber, PCB network, and R5 differential modules.
- Added new native tests for DRC parsing, differential matching, Gerber parsing, and PCB network extraction.

## Verification performed in this environment

| Configuration | Build | CTest |
|---|---|---:|
| GCC Debug, strict warnings | PASS | 42/42 PASS |
| GCC Release, strict warnings | PASS | 42/42 PASS |

The Release build initially exposed the `snprintf` truncation issue and release-only `assert` compilation issues; these were corrected, then the full Release suite passed.

## Not verified here

- MSVC 2026 / Visual Studio 2026 Release build and CTest.
- Actual KiCad 9.0.6 execution of generated project settings/custom rules against the target fixture.
- Actual KiCad DRC JSON produced by the user's exact installed KiCad binary on a real board, beyond the parser's current synthetic tests and the project's existing oracle-related tests.
- ngspice external comparison of the full 13-deck suite.
- Official Ucamco Gerber 2026.05 test corpus.
- Fabricator review of thresholds, stackup, finish, drill tolerances, and manufacturing profile semantics.

A clean GCC test run is evidence of build/test correctness in this Linux environment, not a claim of full Windows, KiCad, CAM, or manufacturing acceptance.
