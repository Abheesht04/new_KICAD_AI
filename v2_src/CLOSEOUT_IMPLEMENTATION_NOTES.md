> **Historical note — superseded 2026-12-03:** This file describes an earlier `v2_src (3)(3).zip` integration and a 31-test state. The current source is the later user-uploaded `v2_src (4).zip`; its authoritative changes, validation and remaining R1–R4 work are in [`AUDIT_REPORT.md`](AUDIT_REPORT.md). Do not use the older “still open” list below as current status.

# Copper source integration work — 2026-12-03

This is a changed-files overlay against the uploaded `v2_src (3)(3).zip` source snapshot. It is not a replacement source tree.

## Included implementation changes

1. **CLI workflow integration**
   - Adds the already-present `copper_cli_workflows.c` to `COPPER_CORE_SOURCES`.
   - Dispatches `build`, `status`, `report`, `debug`, `check`, and `explain` from `main()`.
   - Restores top-level `copper design "..."` and `copper design prompt "..."` prompt capture.
   - Moves the generic `copper user ...` prompt fallback after the explicit user commands. Previously it intercepted `user connectivity`, `user route`, and other commands.
   - Exposes the connectivity command bridge used by `copper check`; `--strict-exit` now returns nonzero for FAIL/UNVERIFIED/INVALID_INPUT connectivity verdicts.
   - Normalizes legacy `copperv2` help prefixes.

2. **Project creation**
   - `copper new <name.kicad_sch|...>` now creates `.copper/build.json` with explicit null board dimensions and empty catalogue/model placeholders. Build correctly blocks until the user supplies required configuration.

3. **R2 electrical readiness gate**
   - Adds `CopperDesignPipelineOptions.require_netlist_verification`.
   - If the caller requires verification but disables the verifier, the pipeline records `NETLIST_VERIFICATION_REQUIRED` and cannot set `electrical_ready`.
   - The production CLI build sets both `verify_netlist` and `require_netlist_verification`.
   - Adds a regression test for the bypass case.

4. **R1 geometry regression correction**
   - The test with two full circles whose centres are 8 mm apart and radii are 5 mm now expects the exact supported result (`G2_OK`, intersecting), rather than the stale `G2_ERR_UNSUPPORTED` expectation.
   - This only corrects the regression expectation; it does not add missing zone, arc-track, custom-pad, or complete DFM geometry support.

5. **Non-KiCad portable JSON output**
   - Adds `copper design export-json --intent R3.json --out DESIGN.json`.
   - Validates the R3 input with Copper's R3 parser, then writes a format-independent `copper.portable-design-package` JSON envelope containing the structured R3 intent.
   - Adds `schemas/copper.portable-design-package.v1.schema.json` and a CLI regression test.
   - This is an interoperable engineering-intent package, not a PCB layout, Gerber, or fabrication export. Third-party tools can consume the R3 intent; no KiCad files are required for this command.

6. **Python discovery**
   - Adds `copper python detect`, which searches PATH for `python` then `python3` using Copper's filesystem helper. Python remains optional to the deterministic C core.

7. **Regression registration**
   - Registers the existing build-gate and build end-to-end CMake tests; they existed in the archive but were not registered in CTest.
   - Adds portable JSON/Python CLI test.

## Files in this overlay

- `CMakeLists.txt`
- `copper_cli.c`
- `design_pipeline.c`
- `design_pipeline.h`
- `tests/test_board_geometry.c`
- `tests/test_design_pipeline.c`
- `tests/test_cli_portable_json.cmake` (new)
- `schemas/copper.portable-design-package.v1.schema.json` (new)
- this note

## Verification performed

Fresh out-of-tree builds from this modified source snapshot:

- GCC Debug: build succeeded; 31/31 CTests passed.
- Clang Debug: build succeeded; 31/31 CTests passed.
- Portable JSON output was parsed by Python's standard JSON parser.
- Python detection CLI was exercised in the Linux environment.

Not performed: MSVC/Windows build, KiCad 9.0.6 oracle run against newly generated projects, or ngspice suite beyond the existing optional test when installed.

## R1–R4 status — do not overclaim

This overlay fixes real integration and readiness defects, but it does **not** complete every R1–R4 acceptance item in the reconstruction plan.

- **R1 still open:** complete zone extraction/refill semantics, arc-track and arc-pad connectivity, full custom/trapezoid pad and rotation coverage, complete geometry-sensitive DFM, large-corpus and stress testing. Unsupported geometry must remain UNVERIFIED.
- **R2 still open:** broader KiCad ERC differential matrix, user-part provenance acceptance, complete required-companion policy/qualification, and placement-dependent companion distance checks.
- **R3 still open:** standalone end-to-end AC and transient requirement fixtures with passing and failing requirements; broader assumptions/clarifications/provenance preservation tests through generation.
- **R4 still open:** read-back fault-injection tests, semantic/storage/revision/evidence identity separation, fuller manifest provenance, actual KiCad report classification/parity, and Windows/Linux deterministic comparison.

The 31/31 result proves the registered source tests pass on GCC and Clang in this Linux environment. It does not prove these remaining engineering capabilities or Windows/KiCad acceptance.
