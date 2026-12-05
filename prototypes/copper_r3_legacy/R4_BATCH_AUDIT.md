> **Historical audit — superseded 2026-12-03:** The read-back fault-injection, parity and oracle-classification gaps described below were addressed in the current closeout source. The current status and remaining R4 limitations are in [`AUDIT_REPORT.md`](AUDIT_REPORT.md).

# Copper — R4 integration batch 1 and remaining-work audit

## Scope and authority

Base: the supplied `Copper_R3_Complete_Source.zip` (unchanged baseline: 23/23 CTests passed on GCC 14.2 Debug). This batch patches the existing native C compiler; no alternate engine, second board model, Python runtime dependency, or LLM implementation is introduced. The English-only R3 contract is retained. No golden test or numerical tolerance was changed. The root source inventory is regenerated for this package; older explicitly named R0/R2 overlay inventories are historical, not current evidence.

## Current code audit versus reconstruction phases

| Phase | Evidence in the supplied tree | Remaining gate |
|---|---|---|
| R0 | `BUG_REGISTRY.md`, `tests/TEST_INDEX.md`, CMake strict FP flags and geometry lint; registered PCB physics tests | Historical B-ID reproducers missing, no Windows CI in archive; Python transition files deliberately retained until KiCad acceptance; geometry lint does not cover every module in plan |
| R1 | `report.c`, `dfm_check.c`, `connectivity.c`, tests cover statuses and unrouted nets | Zones, some arcs/custom pads and performance still limited; compare to KiCad |
| R2 | `part_catalogue.c`, `netlist_verify.c`, `part_companion_verify.c`; `test_r2_verification.c` exercises pin-conflict matrix, source binding and companion policy | Native ERC differential, real user-authored part acceptance, physical companion-distance verification and final readiness gate |
| R3 | `copper_r3.c`, `copper_r3_pipeline.c`, English JSON example and trusted Design State API; DC/lifecycle evidence tests | AC/transient end-to-end fixtures, physical requirements and sourcing, real LLM benchmark; no R3 CLI entrypoint found in `copper_cli.c` |
| R4 | SHA-256 evidence already exists in `optimization_loop.c`; prior generator seeded IDs from raw JSON and stored host paths in manifest | Compiler-v1 batch implemented here; universal canonical design representation, ordered-independent imported-board identity, R3-to-writer adapter, release manifest binding rules/catalogue/versions, Windows/native oracle pending |
| R5 | One optional ngspice divider differential registered; corpus scripts exist | 13-deck suite, matched rule settings, disagreement tables, broader corpus, metamorphic tests and fuzzing |
| R6 | `excellon.c` exists | Complete Gerber parser and artifact-level DFM/read-back matching not established |
| R7 | `placer.c`, `router.c`, `optimization_loop.c` and tests exist | Constraint-driven placement, full multi-layer router, rip-up/reroute and complete hard-gate loop |
| R8 | `pcb_physics.c` has integer resistance intervals; CLI explicitly notes network/current distribution/post-layout MNA unavailable | Full pad-track-via graph, post-layout MNA, IR drop and heating |
| R9 | CLI, catalogue and Design State infrastructure exist | Stable product API, complete import/assembly/source adapters, sandbox and external English LLM evaluation |

## R4 batch changes

- R4-01: canonical compiler-v1 design hash: length-delimited strings (NULL distinguished), fixed-width big-endian integer fields, sorted component references and pin mappings, selected symbol/footprint definition digests. Input byte hash remains independent provenance. The hash seeds deterministic UUIDv8-style identifiers; the existing UUID domain separator and RFC variant/version bits are retained. The selected asset S-expression child order and numeric atom spellings are preserved, not globally normalized. Default placement now follows sorted references. Identical interpreted component/pin ordering permutations generate identical schematic/PCB/project bytes. Semantically equivalent raw JSON with different formatting intentionally has a different raw-input file hash and therefore a different provenance manifest.
- R4-02: generated files are re-read through Copper schematic and board parsers. Compact parsed-tree digests must match the emitted trees. Model comparisons additionally cover component identity, footprint assignment, symbol-pin and pad-net mapping, label/no-connect position, board outline, layer count and unrouted geometry. This is a supported-subset check, not proof of complete electrical equivalence or a full arbitrary-board canonical comparison. Failure prevents manifest publication; partially written directories may remain for diagnosis.
- R4-03: generation manifest schema v3 removes absolute host paths; records raw and canonical identities, selected asset definition hashes, output file SHA-256, native roundtrip status and explicit `UNVERIFIED` external oracle status. Rules/catalogue/library/KiCad versions are null because this compiler path does not consume or attest them. Manufacturing readiness stays false. This is a generation manifest, not a fabrication release manifest.
- R4-04: re-key direct copied footprint graphics, strip copied pad IDs before instance UUID generation, reject overlong reference/pin identifiers (>96 bytes) and ambiguous empty net names. This covers supported direct footprint records; arbitrary nested/unsupported KiCad object kinds are not claimed.

Existing optimizer FNV-style hash is retained only for opaque candidate IDs. Its SHA-256 board evidence includes array ordering and raw parsed IR; it is not yet a universal order-independent canonical identity. Do not replace those hashes casually: they bind optimization action indexes and state evidence. Next batch should define semantic-vs-storage identities and version migrations explicitly.

## Tests performed in this environment

- GCC 14.2 Debug: 24/24 CTests passed.
- Clang 17 Debug: 24/24 CTests passed.
- Clang 17 Debug with ASan + UBSan: 24/24 CTests passed.
- All files in the first generated fixture matched byte-for-byte across those three Linux builds, including both manifests and raw intent copy.
- R4 regression tests: directory/library-root relocation, input permutation and whitespace, raw input provenance, actual file hash agreement, asset/value sensitivity, original footprint UUID removal, generated UUID uniqueness, empty-net and overlong-ID rejection. Positive model readback is covered; deliberate injected readback corruption has not been tested.
- Baseline reference hashes in `docs/R4_LINUX_FIXTURE_SHA256.txt` are observations for comparison, not changed golden tests.

Not performed: native Windows/MSVC, native KiCad 9.0.6, ngspice, real manufacturer export, English model inference. No new readiness claims. Python transition files are retained exactly because the existing owner acceptance gate requires native KiCad validation first. The full R4 phase is NOT closed.

## Windows build and acceptance (Visual Studio 2026 / KiCad 9.0.6)

Extract the full archive in a new directory. Run in PowerShell from `v2_src`. CMake 4.2+ is required for the Visual Studio 18 2026 generator; it defaults to v145. Do not reuse a build folder configured for a different generator.

```powershell
cmake -S . -B build-vs2026 -G "Visual Studio 18 2026" -A x64
cmake --build build-vs2026 --config Debug --parallel
ctest --test-dir build-vs2026 -C Debug --output-on-failure
```

The R4 CTest leaves a fixture in `build-vs2026/r4_reproducibility/first/CopperCompilerFixture`. To compare against Linux reference SHA-256 values, use `Get-FileHash -Algorithm SHA256` on the relative files listed in `docs/R4_LINUX_FIXTURE_SHA256.txt`. Exact archive fixture bytes are required (avoid line-ending conversion). Do not edit the Linux reference to make Windows pass.

Run the native oracle script only after CTest passes, using the actual installed executable path. The script requires a new evidence directory and records raw command output, exit codes, version and report hashes.

```powershell
$kicad = 'C:/Program Files/KiCad/9.0/bin/kicad-cli.exe'
& $kicad version
cmake "-DKICAD_CLI=$kicad" "-DPROJECT_DIR=$PWD/build-vs2026/r4_reproducibility/first/CopperCompilerFixture" "-DEVIDENCE_DIR=$PWD/build-vs2026/r4-kicad-evidence" -P tests/run_R4_kicad_acceptance.cmake
```

Expected: the fixture intentionally has zero tracks/vias; native DRC can return exit 5 (violations), which is not a load failure and must NOT be reported as a DRC pass. Inspect both JSON reports, especially schematic parity. The script does not promote readiness. The KiCad 9.0 documentation supports `sch erc --format json` and `pcb drc --format json --schematic-parity`; exit 5 means rule violations with `--exit-code-violations`. `--refill-zones` is not listed for KiCad 9.0 DRC; do not assume a later-version flag is available. Check actual installed help. No zones in this fixture.

Documentation sources:
- https://cmake.org/cmake/help/v4.2/generator/Visual%20Studio%2018%202026.html
- https://docs.kicad.org/9.0/en/cli/cli.html

## Next code batch (strict order)

1. Complete native MSVC/KiCad evidence, investigate any disagreement rather than weaken tests.
2. Connect R3 resolved design/topology to the existing compiler via a native adapter; keep the trusted clarification/assumption gate and prove an English request-to-artifact path. Current compiler-v1 JSON is not the R3 nested engineering schema.
3. Define one canonical semantic representation for the full design, including supported PCB geometry and constraints, with storage/revision hashes distinguished. Include sorted semantic records and versioned migrations for optimizer evidence.
4. Bind actual rules/catalogue/library versions, oracle evidence and file hashes into a final release manifest; fail closed on missing inputs. Close R4 only after cross-platform and native checks; then proceed to R5.

Owner decisions needed later (do not silently choose policy): representation of stable identities across edits vs design-hash derived UUID changes; auto-add companions versus reject; singleton-net policy outside already typed classes; waiver scope/expiry; exact accepted catalogue and fab rules provenance.

## MSVC follow-up 2 (2026-11-28)

After the owner's Visual Studio 18 / MSVC 19.51 build log, follow-up 2 initializes all local `CopperProject` structures flagged by C4701 and switches the R3/design-pipeline/intent-pipeline tests to `fs_read_file` rather than direct `fopen`. The CTest failures for missing CLI executables were downstream effects of the failed CLI and R3 test builds; all of them pass after these compile errors are fixed in a clean Linux build. GCC, Clang and Clang ASan/UBSan each pass 25/25. Native MSVC must still be rerun on the owner's Windows machine. See `MSVC_FOLLOWUP_2_AUDIT.md`.

## 2026-11-30 follow-up audit

The current source snapshot includes the owner's later root-sheet net-name correction and native route/write/reload CLI milestone, as reported in the conversation. This R0/R1/R2 audit refreshed the `Device:R` catalogue fixture to match the KiCad 9.0.6 symbol embedded in the owner-supplied production schematic, but did not change the compiler-v1 identity model or native acceptance harness. The harness still records ERC/DRC JSON and accepts either no-violation or violation exit status; it does not itself classify every report array into a final readiness verdict. A refreshed native KiCad 9.0.6 run, fault-injected read-back tests, full semantic identity and Windows/Linux comparison remain open. See `R0_R4_REMAINING_AUDIT_AFTER_PATCH.md`.
