# Changelog

## 2026-12-03 — R1–R4 integration audit and closeout increment

- Audited the newly uploaded `v2_src (4).zip`; removed a duplicate `parse_zone_fill()` definition that prevented a strict build.
- Corrected stale R2 mandatory-netlist-verifier and R3 requirement verdict-count assertions to reflect actual pipeline semantics and the intentional UNVERIFIED constraint/provenance result.
- Added reverse KiCad netlist-node-to-PCB-pad parity detection, serialized missing-pad/unmapped-node counters, and `copper design import --strict-parity` exit-code enforcement.
- Added pre-manifest schematic/PCB read-back fault injection in a separate `copper_core_testing` library; production `copper_core` and `copper.exe` do not contain the test hook.
- Added KiCad ERC/DRC JSON report classification fixtures and expanded the manual R4 acceptance script to export S-expression netlists, run strict Copper parity and hash the captured evidence.
- Updated CTest index, bug registry, audit report and full-source hashes.
- Validation: GCC Debug 33/33, Clang Debug 33/33, GCC ASan/UBSan with leak detection 33/33. Windows/MSVC and real KiCad 9.0.6 acceptance remain unrun in this environment.
- See `AUDIT_REPORT.md` for the actual R1–R4 closeout boundary; unsupported geometry and incomplete physical qualification remain UNVERIFIED.


## 2026-12-02 — R3 → R4 typed native KiCad adapter

- Added `copper_kicad_design_compile_json()`, an in-memory compiler-v1 frontend that shares the existing file compiler's schema validation, asset validation, native writing, canonical hashing and Copper parser read-back. The existing compile-options structure and file API remain unchanged.
- Added `copper_r3_kicad_adapter.c/.h` to project a READY, successfully executed R3 result and its resolved R2 parts/assets/pin maps into the restricted compiler-v1 model. The adapter rejects unsupported layers, multi-unit/derived symbols, ambiguous mappings, implicit no-connects, single-terminal nets and missing board dimensions rather than silently degrading the design.
- Preserved exact source R3 JSON in generated `.copper/r3_intent.json`; added `.copper/r3_adapter_report.json` with source/compiler hashes, projected counts, warnings and unverified gaps. Provenance-write failure rolls back the generated project directory.
- Added a voltage-divider vertical-slice CTest covering R3 parse/readiness, part and asset resolution, topology/MNA, native KiCad generation, Copper parser read-back, raw-source provenance, tampered pipeline rejection and compiler-v1 compatibility rejection.
- Adapter output is a candidate only. The initial compiler-v1 PCB remains unrouted and its deterministic preview placement is not R7-legalized. CLI orchestration, Design State artifact/checkpoint registration, native KiCad ERC/DRC acceptance and wider compiler compatibility remain open.
- Fresh GCC 14.2 Debug build succeeds. Focused R3 pipeline, adapter and native compiler tests pass. Full CTest currently reports 26/27 passing; the sole failure is the known stale `test_arc_arc_crossing_support_circles_unverified` expectation in `tests/test_board_geometry.c`, where the current G2 implementation now resolves the crossing.

## 2026-12-01 — R1 geometry closeout increment

- Added symbolic radical-direction arc/arc intersection checks so fractional-nanometre supporting-circle intersection points can be classified without rounding, while retaining `UNVERIFIED` for fractional arc circumcentres or undecidable cases.
- Added end-to-end arc-to-filled-zone connectivity coverage and per-layer filled-island behavior.
- Expanded the KiCad custom-pad geometry fixture to include filled polygons, stroked lines, filled circles and stroked arcs; kept Bezier/unknown primitives explicitly incomplete.
- Corrected finite-sweep negative test direction and changed the rounded-rectangle non-contact regression to expect a proven disconnected-net `FAIL`, preserving its diagnostic print.
- Added R4 board-hash sensitivity for arc midpoint changes; the V3 hash already includes arc tracks, filled-zone polygons, custom-pad primitive shapes/strokes and trapezoid deltas.
- Updated connectivity API documentation, test index and R0-R4 audit to distinguish implemented geometry from remaining fail-closed cases.
- Validation in isolated Linux source: GCC Debug 26/26, GCC ASan/UBSan/LSan 26/26, Clang 17 Debug 26/26. Windows/MSVC and KiCad 9.0.6 native differential/DRC remain pending for this exact source snapshot.



## 2026-11-21 — R0/R1 native C generation and verdict/connectivity reconstruction

- Added `kicad_design_compiler.c/.h`: native C generation of `.kicad_sch`, `.kicad_pcb`, `.kicad_pro`, deterministic `generation_manifest.json`, and `.copper/intent.json` for the supported structured-intent subset.
- Added native C KiCad asset-context extraction for prompt-referenced symbols and footprints, including normalized/deduplicated IDs, symbol pin electrical types and footprint pad metadata. The C CLI no longer invokes Python and CMake no longer registers the legacy Python design-compiler test.
- Added `copper design compile` and `copper assets context` commands; generated schematic and PCB files are round-tripped through Copper's own parsers and tested for deterministic bytes.
- Added R1 report statuses `PASS`, `FAIL`, `UNVERIFIED`, `NOT_APPLICABLE`, and `INVALID_INPUT`, finding severity, reason codes, deterministic reason-count summaries, and JSON/TXT output.
- Added `connectivity.c/.h` and `copper user connectivity`: exact geometry-based per-net connected-component checks for supported pads, straight tracks and plated vias. Functional/power singletons fail; explicitly allowed test-point/reserved singletons pass with warnings only when no orphan copper exists; unspecified singletons are UNVERIFIED. Unrouted net islands and orphan copper islands fail. Unsupported electrical geometry remains UNVERIFIED. Per-net scratch storage is reused to avoid arena growth proportional to net count.
- Hardened connectivity input validation and round-rectangle geometry arithmetic against signed 64-bit overflow. Added direct regression coverage.
- Added focused C tests, a native generator/asset-context/connectivity CLI smoke test, layer-spanning via and singleton-orphan regressions, unknown-net reference checks, unmodelled-geometry DFM tests, report-verdict precedence tests, and `tests/TEST_INDEX.md`. Bumped engineering-design and engineering-findings JSON outputs to schema v2 and added their v2 schema documents.
- Transitional Python generation files remain in `tools/` only until native C output is verified using the owner's installed KiCad 9.0.6. They are no longer linked or called by the C product/CTest path. Delete them after external validation.
- Native `kicad-cli` and ngspice checks remain NOT RUN in this environment; Copper parser round-trip is not represented as KiCad CLI acceptance.
- Current verification after the R0/R1 hardening pass: GCC 14.2 Release 20/20, Debug 20/20, and ASan/UBSan/LSan 20/20; GCC `-fanalyzer` reports no diagnostics in `connectivity.c`, `kicad_design_compiler.c`, `report.c`, `dfm_check.c` and `copper_cli.c`.

## 2026-11-21 — Deterministic physics, evidence identity, targeted tests and source audit (superseded by the R0/R1 entry above)

- Replaced floating-point/`sqrtl` PCB straight-track resistance calculations with integer nanometre geometry, portable `U128` arithmetic, integer square-root bounds and outward-rounded pico-ohm intervals. Registered `pcb_physics.c`, `u128.c` and the focused physics/CLI tests in CMake/CTest.
- Added the `copper user physics board` CLI path with text report output and optional Design State artifact/checkpoint/evidence registration.
- Rounded router BVH half-width expansions outward for odd nanometre dimensions and added a boundary regression test.
- Changed optimizer board/evaluation evidence identities to canonical SHA-256. Retained the legacy compact 64-bit hash only for opaque candidate IDs; introduced v2 JSON evidence schemas while retaining v1 schemas.
- Fixed Design State first-artifact registration so it does not mark untouched pipeline stages STALE.
- Fixed trailing-punctuation normalization for KiCad symbol/footprint library IDs.
- Added focused CTest targets for PCB physics, physics CLI, router, DFM, placer and board geometry. Added conditional CMake tests for ngspice and native KiCad CLI validation when those executables are available.
- The earlier audit snapshot retained the Python KiCad writer because C writers did not yet exist at that time. This R0/R1 change supersedes that state with a bounded native C replacement; the transitional Python scripts remain only until KiCad 9.0.6 external load/ERC/DRC/netlist checks pass.
- Full current validation: GCC Release 18/18, Debug 18/18, ASan/UBSan 18/18; GCC `-fanalyzer` clean for six changed/high-risk C modules. Native KiCad CLI, ngspice and Windows/MSVC were unavailable and are not claimed as passed.
- See `BUG_REGISTRY.md` for historical bug ID status and `AUDIT_REPORT.md` for generated-project smoke results and known limitations.

## Historical changelog records

The entries below preserve claims and context from earlier snapshots. Their referenced test files may not be present in the current archive; see `BUG_REGISTRY.md` before treating any historical entry as independently verified.

## 2026-11-15 — Solver bug regressions, Arena workspace reuse and expander readability

- **Bug IDs:** `B04`, `B05`, `B06`, `B07`, `B08`, `B10`, `B12`, `B13`, `FP-01`, `SPICE-ROOT-01`; `B01-B03` are reported fixed by the maintainer but await original test mapping; `B09`, `B11`, `B14` remain unmapped. See `BUG_REGISTRY.md`.
- **Files changed:** `v2_src/mna.c`, `v2_src/mna.h`, `v2_src/copper_linalg.c`, `v2_src/copper_linalg.h`, `v2_src/copper_spice.c`, `v2_src/copper_spice_expand.c`, `v2_src/copper_spice_expand.h`, `v2_src/copper_spice_fs.c`, `v2_src/copper_spice_fs.h`, `v2_src/README.md`, `v2_src/CHANGELOG.md`, `cmake/CopperFpContract.cmake`, `tests/copper_spice_step23_test.c`, `tests/mna_bug_regressions_test.c`, `tests/cmake_fp_smoke/CMakeLists.txt`, `tests/cmake_fp_smoke/fp_smoke.c`.
- **B04 — `mna.c`:** Preserve signed polarity-normalised MOS `VTO` instead of applying `fabs`; add depletion NMOS and PMOS regressions in `mna_bug_regressions_test.c`.
- **B05 — `copper_spice.c`:** Keep the parser/model default at 27.0 °C and verify the resulting 300.15 K thermal voltage and device operating temperature in `test_default_temperature_is_300_15k`; no model-temperature formula was changed in this hunk.
- **B06 — `mna.c`:** Replace the unbounded-result diode series-resistance inner Newton update with a bracketed Newton method, bisection fallback, finite checks and explicit failure. Add normal series-resistance bias, fail-closed overflow and outer Newton-iteration-exhaustion regressions.
- **B07 — `copper_spice.c`:** Add a regression for the geometric AC sweep ratio and exact final frequency; the already-correct constant-ratio expression is retained, not rewritten by this patch.
- **B08 — `mna.c`:** Replace generic pair-step limiting with PN junction limiting for diode/BJT junctions and polarity-normalised FET limiting for MOS/JFET gate-source updates. Add direct limiter and signed-threshold tests.
- **B10 — `copper_spice.c`, `copper_spice_expand.c`:** Guard suffix lookahead at the end of numeric strings and test `5V`, `1megOhm`, `1mOhm`, `1mil` and `10kOhm`; preserve `meg` versus milli semantics.
- **B12 — `copper_linalg.c`:** Remove active AVX2/FMA intrinsics and the stale disabled SIMD fallback block; use one scalar LU path. This makes the source implementation uniform but does not promise cross-compiler bit identity.
- **B13 — `mna.c`, `copper_linalg.c/.h`:** Replace direct MNA heap allocations with Arena-backed scratch arrays; initialise reusable real/complex LU workspaces outside repeated Newton solve loops, and reset transient scratch between steps. Add a test that solves multiple right-hand sides through one workspace and a source scan for direct MNA heap calls.
- **SPICE-ROOT-01 — `copper_spice_fs.c/.h`:** Add `csp_parse_file_in_root` and make `csp_parse_file` default to the top-level deck directory; lexically normalise `.`/`..` and reject a resolved include outside the allowed root. Symlink escape protection is not implemented and is explicitly documented.
- **FP-01 — `cmake/CopperFpContract.cmake`:** Add opt-in strict floating-point flags (`-fno-fast-math -ffp-contract=off`, `/fp:strict`) for an existing target. The root target graph is intentionally not edited.
- **Regression tests — `tests/copper_spice_step23_test.c`:** Add AC decade ratio, default 300.15 K, suffix, case-insensitive node identity, `gnd` versus `0`, late subcircuit definition, dangerous expression and allowed-root traversal tests.
- **Regression tests — `tests/mna_bug_regressions_test.c`:** Add polarity, PN/FET limiting, reusable real/complex workspace, Newton iteration exhaustion, diode series-resistance and fail-closed overflow tests.
- **Build-policy smoke test — `tests/cmake_fp_smoke/*`:** Add a tiny CMake target that includes the FP helper; its verbose GCC compile command was checked for both required flags.
- **Documentation hunk — `README.md`:** Reformat and update module map, callback ownership, exact syntax scope, conventions, Windows/GCC command examples, B01–B14 bug registry, latest actual test results and extension checklists. This hunk documents the code changes; it is not a solver behaviour change.
- **Not associated with a B-number:** no original descriptions/reproducers were supplied for `B01-B03`, `B09`, `B11` or `B14` in that historical snapshot. Current registry records maintainer-reported status for B01-B03 and keeps B09/B11/B14 unmapped rather than inventing defect descriptions.
- **Not associated with a B-number:** `CHANGELOG.md` records this patch. No other code hunks are intentionally included.

## 2026-11-15 — Step 2/3 SPICE hierarchy and device-model expansion

- **Bug IDs:** `SPICE-001`, `SPICE-002`, `SPICE-003`, `SPICE-004`, `DEV-001`, `DEV-002`, `DEV-003`, `DEV-004`, `SOL-004`, `SPICE-005`, `SPICE-006`.
- **Files changed:** `v2_src/copper_spice.h`, `v2_src/copper_spice.c`, `v2_src/copper_spice_expand.h`, `v2_src/copper_spice_expand.c`, `v2_src/copper_spice_fs.h`, `v2_src/copper_spice_fs.c`, `v2_src/circuit.h`, `v2_src/circuit.c`, `v2_src/mna.h`, `v2_src/mna.c`, `tests/copper_spice_contract_test.c`, `tests/copper_spice_step23_test.c`, `tests/ngspice_fixture_execution_test.c`, `tests/fixtures/include_main.cir`, `tests/fixtures/step23_models.lib`, `tests/ngspice/README.md`, `tests/ngspice/decks/*.cir`, `tests/ngspice/decks/*.tolerance.json`, `v2_src/README.md`, `v2_src/CHANGELOG.md`.
- Added bounded `.INCLUDE`, `.SUBCKT/.ENDS/X` and parameter-expression expansion; include callback and nesting limits are documented in the README.
- Added diode breakdown/capacitance/temperature model fields, BJT junction capacitances and MOS small-signal capacitance approximations; full transient charge and full vendor model families remain out of scope.
- Added `.IC`, `.NODESET`, `.TEMP`, `TNOM`, AC/DC/transient analysis parsing and filesystem include adapter.
- Added a Copper-side execution test and candidate ngspice decks; external ngspice differential remains NOT RUN where ngspice is not installed.

## 2026-11-28 — R4 MSVC follow-up 2: definite initialization and portable test reads

- Initialized all local `CopperProject` output structures in `copper_cli.c`, addressing the C4701 dataflow diagnostics reported by Visual Studio 2026.
- Replaced direct `fopen` reads in R3, design-pipeline and intent-pipeline tests with the project's `fs_read_file` abstraction and explicit capacity checks, addressing the observed C4996 and making the test file readers consistent across platforms.
- Extended the MSVC source-hygiene CTest to reject direct `fopen` use in test C files.
- Root-caused the CTest missing-executable errors in the supplied log: the CLI and R3 test executables had not been produced because their compilation failed. After the source fixes, the physics CLI, native KiCad generation CLI and R4 reproducibility tests all run normally.
- Verification for this follow-up: GCC Debug 25/25, Clang Debug 25/25, Clang ASan/UBSan 25/25. Native MSVC 19.51 rebuild remains pending owner retest; `/W4 /WX` is not relaxed.

## 2026-12-01 — R1 trapezoid-pad connectivity and R4 board-identity follow-up

- Board-pad parsing now retains KiCad `rect_delta`; exact-cardinal connectivity creates the trapezoid's four physical corners using the full delta specified by KiCad's `TransformTrapezoidToPolygon`. Pad AABBs include the full delta with outward rounding and checked arithmetic. Degenerate/collapsed and two-axis delta shapes fail closed; non-cardinal trapezoid rotations remain unsupported/UNVERIFIED.
- Added PCB parser, AABB/rotation, invalid-delta, X-delta and Y-delta connectivity regressions. The connectivity fixtures attach a second pad only through the trapezoid extension, not the rectangular base.
- Bumped the optimization board-hash domain to `COPPER-BOARD-SHA256-V2` and included both `trapezoid_delta` coordinates. A regression proves a one-nanometre delta change changes the board SHA-256, preventing stale optimization actions from surviving this geometry edit.
- Validation in the isolated Linux environment: GCC Debug 26/26, ASan/UBSan with leak detection 26/26, and fresh-extraction patch-apply/build/CTest 26/26. Windows/MSVC and native KiCad 9.0.6 checks for this increment remain owner-side validation.

## 2026-12-01 — R1 finite-width arc connectivity and R4-safe geometry verification

- Added reusable finite-width arc-to-segment geometry and used it for arc-to-track, arc-to-oval/capsule and supported polygon-edge contacts. Arc-to-circle checks include circular pads and plated vias; arc-to-quad/polygon checks include filled polygon interiors and boundary edges.
- Added arc-to-arc geometry for concentric sweeps, finite-width common-normal proximity, and finite-sweep circle-crossing analysis. At this intermediate stage some fractional-coordinate supporting-circle intersections still returned `G2_ERR_UNSUPPORTED`; the later R1 geometry closeout entry below supersedes this with symbolic radical-direction comparisons for decidable cases.
- Added geometry and connectivity regressions for exact integer crossings, finite-sweep exclusions, fractional crossings, endpoint connections, interior track crossing and rectangular-pad interior contact. Existing test output lines and diagnostics in the owner-provided test files were retained.
- Corrected an integration defect in the uploaded `g2_types.c`: removed a duplicate local `G2Point point` declaration and unreachable calls to the connectivity-only `checked_add_nm()` helper from the G2 intersection-point routine.
- Updated connectivity API documentation, geometry test index and R0-R4 remaining-work records to distinguish implemented arc cases from the then-pending zone/custom-pad/roundrect work. Later geometry closeout entries supersede that scope.
- Validation in the isolated source copy: GCC 14.2 Debug full build and CTest 26/26; GCC ASan/UBSan with leak detection full build and CTest 26/26. Windows/MSVC and KiCad 9.0.6 external validation of this arc-to-arc increment remain pending owner-side execution.

## 2026-12-01 — R1 geometry closeout and R4 board identity V3

- Completed the imported filled-zone-island connectivity path: each stored KiCad `filled_polygon` is parsed in board coordinates with its copper layer and used as a conductive polygon. Added arc-to-zone interior coverage, island separation and layer-separation regressions. Unfilled/legacy fill data remains `UNVERIFIED`; Copper does not independently refill zones or calculate thermal spokes/priority/clearance cutouts.
- Completed the supported custom-pad primitive subset: filled polygons, rectangles and circles; stroked lines, polygon/rectangle boundaries, circles and three-point arcs. Expanded the KiCad custom-pad fixture to exercise filled circles and stroked arcs. Bezier/unknown primitives and unsupported anchors remain `UNVERIFIED`.
- Added arc-to-rounded-rectangle contacts and negative-sweep regressions. Preserved the owner-provided test debug statements.
- Replaced rounded intersection-point construction with symbolic signed-radical direction/sweep predicates for supported fractional-nanometre supporting-circle crossings. Arc objects whose circumcentres themselves are fractional nanometres remain unsupported because `G2Arc` currently stores an integer centre.
- Extended `COPPER-BOARD-SHA256-V3` to cover trapezoid delta, arc control points, filled-zone vertices and custom-pad primitive geometry. Added hash-sensitivity regressions.
- Final isolated Linux verification: GCC 14.2 Debug 26/26, GCC ASan/UBSan with leak detection 26/26, Clang 17 Debug 26/26. GCC `-fanalyzer` reported no diagnostics for `g2_types.c`, `connectivity.c`, `board.c`, `board_kicad.c`, `optimization_loop.c` and `dfm_check.c`. Windows/MSVC and KiCad 9.0.6 external validation of this exact final snapshot remain owner-side checks.
- Remaining R1 boundaries are documented in `ARC_CONNECTIVITY_UPDATE.md` and `R0_R4_REMAINING_AUDIT_AFTER_PATCH.md`: fractional arc circumcentres, custom-pad Beziers/unknown shapes, non-cardinal trapezoid transforms, complete mixed-object DFM clearance, independent zone refill semantics, and a larger native KiCad board corpus/stress run.

## 2026-11-30 — R0/R1/R2 hygiene and correctness follow-up

- Added `copper_spice_fs_tests` for rooted SPICE include acceptance and lexical escape rejection; Linux additionally tests symlink escape.
- Improved physical connectivity candidate generation with the deterministic G2 BVH broad phase and per-net DSU root marks while retaining exact narrow-phase intersection checks and fail-closed unsupported-geometry verdicts.
- Rejected duplicate KiCad symbol names, ambiguous/non-one-to-one symbol-pin to footprint-pad mappings, and malformed companion connection-array storage.
- Refreshed the catalogue-resolution Device:R fixtures to match the KiCad 9.0.6 symbol metadata captured in the owner-provided production schematic; a wildcard footprint filter is no longer treated as a concrete package assignment.
- Updated R0 test/bug inventories and regenerated whole-tree manifests for the clean source snapshot.
- Linux GCC 14.2 Debug: 26/26 CTests passed. GCC ASan/UBSan with leak detection: 26/26 passed. MSVC execution of this exact 26-test overlay and native KiCad 9.0.6 acceptance of the refreshed fixture remain pending owner verification.
