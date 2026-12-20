# Copper R4 — MSVC follow-up 2 (after owner's Visual Studio 2026 log)

## Input and scope

This follow-up is based on the exact `Copper_R4_Batch1_Msvc_Fixed_Complete_Source.zip` that the owner reported compiling. It does not change the Copper architecture, CMake warning policy, `/W4`, `/WX`, or numerical tolerances.

The owner's log identified three potentially uninitialized `CopperProject` objects used by CLI report-path construction, one `fopen` C4996 in the R3 test, and four CTest failures caused by executables not being produced after those compile errors.

## Fixes applied

1. **C4701 — `copper_cli.c`:** zero-initialize every local `CopperProject` output object (`CopperProject project = {0};`, `CopperProject state_project = {0};`). The project open/create helpers populate these structures on success. The zero-initialized state makes every field deterministic even on paths that return or diagnose an incomplete operation and satisfies MSVC's dataflow analysis.
2. **C4996 — `tests/test_r3.c`:** replace direct `fopen`/`fread` use with `fs_read_file`, the project's existing cross-platform filesystem abstraction. Copy only after checking the returned allocation and capacity; free the allocated buffer on both success and failure.
3. **Consistent test file I/O:** convert the corresponding test file readers in `test_design_pipeline.c`, `test_r3_pipeline.c`, and `test_intent_pipeline.c` to `fs_read_file`. This removes direct test CRT dependencies and applies the same size-checked read behaviour throughout the pipeline tests.
4. **Source hygiene regression:** extend `tests/check_msvc_source_hygiene.cmake` to reject future direct `fopen` calls in test `.c` files, alongside the existing unsafe string CRT and signed-char-literal checks.

The previous R4 follow-up changes remain present, including the `kicad_assets.c` const-correctness fix and the fixes for C4310/C4996 in the earlier files.

## Understanding the CTest failures in the owner's log

- `copper_physics_cli_tests`, `copper_native_kicad_generation_cli`, and `test_R4_01_02_03_04_reproducibility` execute the `copper` program via `$<TARGET_FILE:copper>`. Because `copper_cli.c` did not compile, that executable did not exist; their `COPPER_EXECUTABLE is missing` / `no such file or directory` diagnostics were downstream symptoms.
- `copper_r3_tests` was not generated because `tests/test_r3.c` failed C4996. CTest therefore reported the executable as not found.
- No CMake executable-path rewrite was required. Once the compile errors are removed, those tests execute and pass.

## Verification performed for this follow-up

From a clean extraction of the supplied fixed R4 source, after these changes:

- GCC Debug: 25/25 CTests passed.
- Clang 17 Debug: 25/25 CTests passed.
- Clang 17 Debug with ASan + UBSan: 25/25 CTests passed.
- The `test_msvc_source_hygiene` CTest passes and scans the project source.
- `git diff --check` equivalent whitespace review completed; no warning policy has been disabled.

**Not yet verified:** a native MSVC 19.51 / Visual Studio 18 build of this exact follow-up archive. The owner's supplied log confirms the compiler/toolchain version, but predates this follow-up. The next acceptance is the owner's fresh Windows build and CTest run.

## About `pwsh.exe` messages in the supplied build log

The archive's root `CMakeLists.txt` does not invoke `pwsh.exe`; no registered CTest requires PowerShell 7. The only `pwsh.exe` mention is in an optional Manus stress PowerShell script, outside the CMake build/test path. The repeated messages in the owner's MSBuild transcript did not stop other targets from compiling and are not the cause of the missing `copper` or `copper_r3_tests` binaries. If they continue after the clean build, capture them separately; do not install or invoke an extra shell just to make the C/CMake test suite pass.

## Windows retest

Extract this archive to a new directory. From `v2_src`, use a fresh build directory (do not reuse the previous source tree's generated build):

```powershell
cmake -S . -B build-vs2026 -G "Visual Studio 18 2026" -A x64
cmake --build build-vs2026 --config Debug --parallel
ctest --test-dir build-vs2026 -C Debug --output-on-failure
```

Expected CTest count: 25. Keep `/W4 /WX` enabled. If MSVC reports another warning, preserve the full diagnostic including file, line, warning number and project target.
