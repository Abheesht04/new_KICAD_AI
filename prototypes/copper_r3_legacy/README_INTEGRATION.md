# Copper V2 — current source integration and acceptance

The current source is the complete user-uploaded `v2_src (4).zip` tree plus the targeted full-file closeout overlay delivered with this audit. The overlay ZIP contains **complete changed files**, not patch files. Extract it into the root of your existing `v2_src` directory and allow matching paths to overwrite the uploaded versions. Back up the tree first and compare any owner-local edits.

## Current status

- The overlay includes the file-scope `copper_cli_user_connectivity_bridge()` prototype in `copper_cli_workflows.c`, avoiding the block-scope `extern` that caused MSVC C4210 in the separately uploaded older copy.
- The audited source registers 33 always-on CTests.
- Linux verification: GCC 14.2 Debug 33/33, Clang 17 Debug 33/33, GCC ASan/UBSan with leak detection 33/33.
- The optional ngspice differential is registered only when CMake finds ngspice.
- Windows/MSVC `/W4 /WX` and real KiCad 9.0.6 acceptance remain required owner-side checks; these were not run in the Linux environment.
- Unsupported R1 geometry remains `UNVERIFIED`; this is not a manufacturing-ready release.

See [`AUDIT_REPORT.md`](AUDIT_REPORT.md) for the detailed R1–R4 implementation and residual gaps, [`BUG_REGISTRY.md`](BUG_REGISTRY.md) for current status versus historical reports, and [`tests/TEST_INDEX.md`](tests/TEST_INDEX.md) for the exact test list.

## Windows / MSVC

From PowerShell at the source root, use the already-configured Visual Studio 2026 build or configure a fresh one:

```powershell
cmake -S . -B build-vs2026 -G "Visual Studio 18 2026" -A x64
cmake --build build-vs2026 --config Debug --parallel
if ($LASTEXITCODE -ne 0) { throw "MSVC build failed." }
ctest --test-dir build-vs2026 -C Debug --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "MSVC CTest suite failed." }
```

## KiCad 9.0.6 external acceptance

After the MSVC build and CTest pass, run `tests/run_R4_kicad_acceptance.cmake` with `KICAD_CLI`, `COPPER_EXE`, `PROJECT_DIR` and a **new** `EVIDENCE_DIR` for each run. It requests ERC/DRC JSON, classifies finding arrays and ignored checks, exports a KiCad S-expression netlist, runs Copper design import with strict parity, and hashes the evidence. Inspect `oracle_summary.json`; do not infer manufacturing readiness from successful file generation or a passing unit test.

## Linux build/test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

For sanitizers configure with `-DCOPPER_SANITIZE=ON`.
