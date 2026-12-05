> **Historical note — superseded 2026-12-03:** This was an earlier bounded overlay plan. Current source changes and validation are documented in [`AUDIT_REPORT.md`](AUDIT_REPORT.md), and current integration files are listed in [`OVERLAY_README.md`](OVERLAY_README.md) in the delivered overlay ZIP. Do not apply the old patch instructions in this file.

# Copper R1-R4 bounded closeout

This overlay is based on the source snapshot uploaded in this conversation, plus the Batch B/C CLI module that was generated earlier. It is a targeted closeout patch, not a replacement source tree. Apply from the `v2_src` root and inspect each hunk before accepting it into your merged Windows tree.

## Files changed

- `design_pipeline.h/.c`: add `require_netlist_verification`; when enabled, the verifier is guaranteed to run (using the documented default policy if no options were supplied), and `electrical_ready` requires a PASS result.
- `tests/test_design_pipeline.c`: prove that the required flag alone activates the R2 verifier.
- `copper_cli_workflows.c` (separate patch): Batch B/C build sets both `verify_netlist` and `require_netlist_verification`.
- `tests/test_r3_pipeline.c`: add AC and transient end-to-end intent → catalogue → circuit/MNA → requirement verdict fixtures.
- `kicad_design_compiler.h/.c`, `tests/test_kicad_design_compiler.c`: inject a one-shot generated-file corruption under `COPPER_TESTING` and verify that native read-back rejects it before manifest publication.
- `CMakeLists.txt`: build a separate `copper_core_testing` only for the read-back fault-injection test; production `copper_core` and `copper.exe` do not contain that test hook. Register `copper_kicad_oracle_json_tests`.
- `tests/kicad_oracle_report.cmake`, `tests/test_kicad_oracle_json.cmake`: strict classification of KiCad 9 ERC/DRC report arrays, including severities, exclusions and ignored checks. Missing or unknown schema fields do not become a false PASS.
- `tests/run_R4_kicad_acceptance.cmake`: request all ERC/DRC severities, classify actual report arrays, export KiCad netlist, hash inputs and reports, and emit `oracle_summary.json` plus `evidence.txt`.

## R1 decision: stop expanding the current geometry scope

The current geometry/DFM implementation has tests for its supported exact shapes and explicit regressions ensuring unsupported cases remain `UNVERIFIED` (fractional-centre arcs, incomplete custom-pad geometry, non-cardinal trapezoids, and unsupported zone/clearance coverage). That is the bounded R1 contract for this milestone. Do not upgrade those unsupported cases to PASS or claim arbitrary KiCad geometry support. Expand the supported envelope only when a real board-corpus case justifies it.

## Acceptance scope

- R1: supported integer geometry and connectivity checks pass; unsupported geometry fails closed as `UNVERIFIED`.
- R2: pipeline/CLI requires explicit terminal netlist verification before setting `electrical_ready`.
- R3: DC baseline plus AC and transient requirement paths have end-to-end regression coverage.
- R4: generated `.kicad_sch/.kicad_pcb` read-back rejects corrupted output; oracle report arrays are classified and saved with hashes.

This does **not** claim full semantic equality between Copper topology and KiCad's exported XML netlist. The oracle records `netlist_export=PASS` and `semantic_parity=UNVERIFIED` until a dedicated comparator is implemented and tested. This is intentionally separated from successful CLI export.

## Verification performed on this overlay

- Compiler: GCC 14.2.0; CMake Debug.
- Full build: passed.
- CTest: **27/27 passed**.
- Full acceptance-script flow: exercised with a fake KiCad 9.0.6 CLI; clean ERC classified PASS, a deliberately unrouted DRC with one unconnected item classified FAIL, netlist export recorded PASS and semantic parity retained as UNVERIFIED.
- User-reported Windows KiCad 9.0.6: ERC exit 0, DRC exit 5 on the intentionally unrouted fixture, KiCad netlist export succeeded. Those logs establish command execution only; run the updated acceptance script to get the classified report summary.

No MSVC result is claimed. Your merged Windows source must run the build and all CTests after applying this patch.

## Apply

From PowerShell in `v2_src`:

```powershell
# Review/apply the core closeout patch (Git is not required for the source tree,
# but git apply is convenient if available):
git apply --check .\Copper_R1_R4_Closeout.patch
git apply .\Copper_R1_R4_Closeout.patch

# Apply the one-line CLI integration patch:
git apply --check .\Copper_CLI_R2_Required.patch
git apply .\Copper_CLI_R2_Required.patch
```

If your local CMakeLists has moved relative to the uploaded snapshot, merge the CMake hunks manually: do not replace your file. Ensure the test-only library is separate and that only `copper_kicad_design_compiler_tests` links to `copper_core_testing`.

Then configure/build/test. The KiCad acceptance script now requests `--severity-all`; choose a fresh evidence directory for each run because it refuses to overwrite stale evidence.
