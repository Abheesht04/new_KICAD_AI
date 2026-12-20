# Copper R5–R9 manual integration overlay

This archive is a **path-preserving source overlay**, not a replacement project. It contains complete copies of files that differ from, or are new relative to, the uploaded `v2_src (6)(1).zip` source tree.

## Integration procedure

1. Make a source-control commit or a separate backup of your current Copper working tree.
2. Extract this archive into the Copper project root, preserving relative paths.
3. For an existing file in the archive, review the complete replacement against your current working copy before overwriting. These files were prepared against the uploaded ZIP; local edits made after that upload are not included.
4. Add new files at the paths shown.
5. `CMakeLists.txt` is a complete replacement from the audited source baseline with the new source modules, tests, and deterministic-module lint entries. If you changed CMake after uploading the baseline, merge the additions rather than blindly overwriting your newer CMake file.
6. Review `AUDIT_REPORT.md` and `RESEARCH_AND_ROADMAP.md` before treating any phase as accepted.

## Included development

- R5: KiCad DRC JSON normalization and conservative differential comparison.
- R6: Gerber modal parser for a defined subset, preserving ordered operations, polarity, transforms, attributes, and source locations.
- R7: deterministic single-layer route planning over the existing A* implementation, staged track overlay, and expansion budgets.
- R8: endpoint-based physical network extraction, exact contact checks for the supported subset, track resistance intervals, and conservative via/pad topology.
- R9: Design State evidence capture for native KiCad DRC artifacts.
- Shared: native pad UUID preservation and board-object references.

## Build and test on the Windows-first toolchain

From PowerShell at the project root:

```powershell
cmake --build build-vs2026 --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw "Release build failed" }

ctest --test-dir build-vs2026 -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "Release CTest failed" }
```

Do not interpret the Linux GCC results in the audit report as a substitute for this Windows/MSVC run or for an actual KiCad 9.0.6 DRC execution.

## Patch and integrity files

- `Copper_R5_R9_Manual_Integration_Overlay.patch` is a unified patch against the uploaded ZIP baseline.
- `SHA256SUMS.txt` lists SHA-256 hashes of the source and documentation files in this overlay (excluding the checksum file itself).
- `AUDIT_REPORT.md` records what was inspected, changed, tested, and not externally verified.
- `RESEARCH_AND_ROADMAP.md` records standards research and prioritized engineering additions. Recommendations are not claims of implementation.
