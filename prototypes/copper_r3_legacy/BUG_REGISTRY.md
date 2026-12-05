# Copper V2 bug and verification registry

This registry separates current source/test evidence from historical changelog statements. A build passing does not prove every historical bug fix. A bug is marked **Verified fixed in this snapshot** only when there is a reproducible regression test in the current tree or a focused test added in this audit.

## Current closeout status — 2026-12-03 (authoritative for this source snapshot)

The table below supersedes stale phase/open-item statements later in this historical registry. See `AUDIT_REPORT.md` for the full implementation scope and residual limitations, and `tests/TEST_INDEX.md` for all 33 current CTests.

| Area | Current source/test result | Remaining acceptance boundary |
|---|---|---|
| R1 | Duplicate zone-fill parser definition removed; saved filled polygons are imported; supported integer geometry/connectivity and fail-closed cases are covered by tests. | Zone refill/thermal semantics, fractional-centre arc model, Bezier/unknown custom primitives, non-cardinal trapezoids, full DFM combinations and a real board corpus remain open. |
| R2 | Required netlist verifier cannot be bypassed by disabling the optional flag; CLI build requires verification. Catalogue, pin mapping, provenance fields and companion checks have regression coverage. | Broader native KiCad ERC differential, full user-part review lifecycle, real placed-distance checks, companion insertion policy and final fabrication-readiness gate remain open. |
| R3 | DC plus AC and transient requirement paths include passing/failing end-to-end tests; current expected verdict counters are corrected. | Broader requirement types and complete assumptions/clarification/provenance flow through native artifact generation remain open. |
| R4 | Bidirectional netlist/PCB pad parity, strict CLI exit, pre-manifest read-back fault injection, post-generation manifest tamper detection and KiCad JSON report classification are tested. | Actual KiCad 9.0.6 run, Windows/Linux cross-platform reproducibility and complete release provenance/authentication remain open. |
| Build validation | GCC Debug, Clang Debug and GCC ASan/UBSan+leak-detection each pass 33/33 CTests in the audited Linux tree. | Exact final Windows/MSVC `/W4 /WX` build and CTest still required. |

The source tree contains **33 always-on CTests** in this environment. The optional ngspice test is not registered when ngspice is absent. The KiCad acceptance script is an external run, not part of CTest.

## Additional regressions in the 2026-12-03 closeout

| ID | Change | Regression evidence |
|---|---|---|
| R1-DUP-ZONE-FILL-PARSER-01 | Removed a duplicate `parse_zone_fill()` definition found in the newly uploaded source tree; no change to the retained importer contract. | Strict GCC/Clang build and `copper_board_geometry_tests`. |
| R2-REQUIRED-NETLIST-GATE-01 | Corrected the stale test to prove that `require_netlist_verification` itself activates verification and blocks `electrical_ready` on a non-PASS result. | `tests/test_design_pipeline.c`; `copper_design_pipeline_tests`. |
| R3-AC-TRAN-VERDICT-COUNTS-01 | Corrected aggregate requirement/constraint verdict counts; retained explicit AC and transient PASS/FAIL result assertions. | `tests/test_r3_pipeline.c`; `copper_r3_pipeline_tests`. |
| R4-BIDIRECTIONAL-PARITY-01 | Added reverse KiCad netlist-node to PCB-pad verification and explicit unmapped-node/missing-pad counters. | `tests/test_design.c`; `copper_design_tests`; strict-parity CLI integration test. |
| R4-PREMANIFEST-READBACK-FAULT-01 | Added schematic and board corruption between generation and native read-back; failure prevents manifest publication. Hook is compiled only in `copper_core_testing`. | `tests/test_kicad_design_compiler.c`; `copper_kicad_design_compiler_tests`. |
| R4-KICAD-REPORT-CLASSIFIER-01 | Added schema-aware ERC/DRC JSON classification; malformed/unknown content is UNVERIFIED, not PASS. | `tests/test_kicad_oracle_json.cmake`; `copper_kicad_oracle_json_tests`. |
| R4-STRICT-PARITY-CLI-01 | Added `--strict-parity` exit-code enforcement for design import. | `tests/test_design_import_strict_parity.cmake`; `copper_design_import_strict_parity_tests`. |

## Historical IDs from the prior maintainer changelog

| ID | Current status | Evidence / missing information |
|---|---|---|
| B01 | Reported fixed by maintainer; not independently verified | The user reports this was fixed earlier. The uploaded baseline does not contain the original bug description, reproducer, or a uniquely mapped current regression test. Keep the ID, but do not claim independent proof. |
| B02 | Reported fixed by maintainer; not independently verified | Same evidence limitation as B01. Original report/reproducer/test mapping is absent from this source snapshot. |
| B03 | Reported fixed by maintainer; not independently verified | Same evidence limitation as B01. Original report/reproducer/test mapping is absent from this source snapshot. |
| B04 | Historical fix claimed; current dedicated proof unavailable | The 2026-11-15 changelog describes signed MOS VTO polarity handling and refers to `mna_bug_regressions_test.c`; that named test file is not present in this archive. Current MNA test suite passes, but does not provide a dedicated B04 mapping here. |
| B05 | Historical fix claimed; current dedicated proof unavailable | Changelog describes 27 °C default / 300.15 K thermal-voltage handling and references a named test not present in this archive. |
| B06 | Historical fix claimed; current dedicated proof unavailable | Changelog describes bracketed diode series-resistance Newton updates and failure paths; the named historical regression file is absent. |
| B07 | Historical fix claimed; current dedicated proof unavailable | Changelog describes geometric AC sweep ratio and exact final frequency; the named historical regression file is absent. |
| B08 | Historical fix claimed; current dedicated proof unavailable | Changelog describes PN/FET junction limiting; the named historical regression file is absent. |
| B09 | Unmapped / needs original report | No description, reproducer, or current test mapping is present in this archive. |
| B10 | Historical fix claimed; current dedicated proof unavailable | Changelog describes SPICE suffix lookahead and `meg`/milli distinctions; the named historical regression file is absent. |
| B11 | Unmapped / needs original report | No description, reproducer, or current test mapping is present in this archive. |
| B12 | Historical scalar-LU change recorded; cross-compiler bit identity not claimed | Changelog says AVX2/FMA paths were removed in favor of scalar LU. Current source uses the scalar path, but no dedicated test mapping from the historical change is included here. |
| B13 | Historical Arena/workspace change recorded; dedicated historical test absent | Changelog describes arena-backed MNA scratch and reusable LU workspaces. The historical test file named in that changelog is absent from this archive. |
| B14 | Unmapped / needs original report | No description, reproducer, or current test mapping is present in this archive. |
| FP-01 | Build policy present; Linux current snapshot verified; exact final Windows snapshot pending | Root CMake applies `-fno-fast-math -ffp-contract=off` on GCC/Clang and `/fp:strict` on MSVC. Linux GCC 14.2 Debug, GCC ASan/UBSan/LSan, and Clang 17 Debug each pass 26/26. The owner reported 26/26 on Windows after the earlier arc-to-segment increment; the exact final zone/custom-pad/symbolic arc-to-arc snapshot still requires a fresh MSVC run. |
| SPICE-ROOT-01 | Dedicated regression added; Linux lexical and symlink tests pass; exact final Windows run pending | `tests/test_spice_fs.c` and CTest `copper_spice_fs_tests` cover in-root include acceptance, parent traversal rejection, absolute-path escape rejection and (non-Windows) symlink escape rejection. The test is part of the 26-test suite; rerun it on Windows with the exact final source. |

## Issues fixed and tested in this audit

| ID | Change | Regression evidence |
|---|---|---|
| PHY-U128-01 | Replaced compiler-dependent `sqrtl`/`long double`/`double` PCB resistance calculation with integer nanometre geometry, portable U128 arithmetic, integer square-root bounds and outward-rounded pΩ resistance intervals. | `tests/test_pcb_physics.c`; CTest `copper_pcb_physics_tests`; `tests/run_physics_cli.cmake`; CTest `copper_physics_cli_tests`. |
| RTR-BVH-ODD-NM-01 | Router BVH box expansion rounds positive half-widths outward, including odd-nanometre widths. | `tests/test_router.c`; CTest `copper_router_tests`. |
| OPT-SHA-01 | Board/evaluation evidence hashes now use canonical SHA-256; FNV-style 64-bit hashing remains only for opaque candidate IDs. JSON evidence schemas are versioned v2. | `tests/test_optimization_loop.c`; CTest `copper_optimization_tests`. |
| DS-ART-FIRST-01 | First artifact registration regression is fixed as above. | Same test. |
| DFM-TEST-01 | Added direct width and clearance failure tests for DFM. | `tests/test_dfm.c`; CTest `copper_dfm_tests`. |
| PLACER-TEST-01 | Added deterministic first-fit and missing-courtyard fail-closed tests. | `tests/test_placer.c`; CTest `copper_placer_tests`. |
| BOARD-AABB-ODD-01 | Added outward-rounded AABB tests for odd pad dimensions, rotated pads and 1 nm edges. | `tests/test_board_geometry.c`; CTest `copper_board_geometry_tests`. |
| KICAD-ID-PUNCT-01 | Native C asset-context library ID normalization treats trailing sentence punctuation consistently for symbol and footprint IDs. | `tests/test_kicad_design_compiler.c`; CTest `copper_kicad_design_compiler_tests`; CLI smoke `tests/run_kicad_design_compile_cli.cmake` / `copper_native_kicad_generation_cli`. |

| R0-SPICE-ROOT-REGRESSION-01 | Added an always-registered CTest for rooted SPICE include handling, including lexical traversal and absolute escape rejection; Linux additionally exercises symlink escape. | `tests/test_spice_fs.c`; CTest `copper_spice_fs_tests`; GCC Debug and ASan/UBSan runs pass. Windows execution remains pending. |
| R1-CONNECTIVITY-BVH-01 | Replaced the typical all-pairs conductive-shape exact-intersection scan with deterministic BVH AABB candidate generation, preserving exact same-net/common-layer shape intersection as the narrow phase. Added root-mark arrays for per-net DSU component counting. Extreme-coordinate BVH construction can fall back to exact brute force; unsupported arc intersections, unfilled/legacy zones and incomplete primitive geometry remain UNVERIFIED. | `connectivity.c`; CTest `copper_connectivity_tests`; full GCC Debug and ASan/UBSan suites pass. The subsequent geometry closeout adds supported arc, zone and custom-pad objects; see the R1 closeout rows below. |
| R1-TRAPEZOID-PAD-01 | Board import retains KiCad `rect_delta`; connectivity constructs the four pad corners using KiCad's full-delta transform, and pad AABBs conservatively include the full delta. Degenerate triangle cases, two-axis deltas and non-trapezoid deltas are rejected. Exact connectivity currently supports cardinal pad rotations; unsupported rotations remain UNVERIFIED. | `board.h`, `board_kicad.c`, `board.c`, `connectivity.c`; `tests/test_board_geometry.c`, `tests/test_connectivity.c`; CTests `copper_board_geometry_tests` and `copper_connectivity_tests`; GCC Debug and ASan/UBSan 26/26. Windows/MSVC rerun of the exact final full-source snapshot is pending. |
| R1-ARC-SEGMENT-01 | Added finite-width circular-arc to finite-segment/capsule checks, including endpoint, exact interior crossing and distance-threshold cases. Polygon boundary edges use the same predicate; ambiguous fractional cases remain UNVERIFIED. | `g2_types.c/.h`, `connectivity.c`; `tests/test_board_geometry.c`, `tests/test_connectivity.c`; `copper_board_geometry_tests`, `copper_connectivity_tests`; full GCC Debug and ASan/UBSan 26/26. |
| R1-ARC-ARC-01 | Added arc-to-arc connectivity for concentric sweeps, common-normal finite-width proximity and symbolic signed-radical finite-sweep crossing checks. Some fractional-nanometre supporting-circle intersection points can now be resolved without rounding when both sweeps are decidable; ambiguous angular/range cases and fractional circumcentres remain G2_ERR_UNSUPPORTED and map to net UNVERIFIED. | `g2_types.c/.h`, `connectivity.c`; `tests/test_board_geometry.c`, `tests/test_connectivity.c`; `copper_board_geometry_tests`, `copper_connectivity_tests`; full GCC Debug and ASan/UBSan 26/26. Windows/MSVC rerun of the exact final full-source snapshot remains pending. |
| R4-BOARD-HASH-V2-TRAPEZOID-01 | Intermediate milestone: canonical optimizer board identity included both `rect_delta` coordinates under V2. Superseded by `R4-BOARD-HASH-V3-GEOMETRY-01`. | `optimization_loop.c`; `tests/test_optimization_loop.c`; CTest `copper_optimization_tests`. |
| R1-ZONE-FILL-01 | Parses KiCad `filled_polygon` islands with per-layer identity and uses the imported filled polygons for conductive connectivity. Unfilled, legacy or invalid fill remains `UNVERIFIED`. | `board.h`, `board_kicad.c`, `connectivity.c`; `tests/test_board_geometry.c`, `tests/test_connectivity.c`; CTests `copper_board_geometry_tests` and `copper_connectivity_tests`. |
| R1-CUSTOM-PAD-PRIMITIVES-01 | Models filled polygon/rectangle/circle and stroked line/polygon/rectangle/circle/arc primitive subset. Beziers, unknown primitives and unsupported anchors remain `UNVERIFIED`. | `board.h`, `board_kicad.c`, `connectivity.c`; custom-pad KiCad fixture; geometry/connectivity CTests. |
| R1-ARC-ROUNDRECT-01 | Adds finite-width arc-to-rounded-rectangle contact using straight boundaries and finite corner arcs; uncertain predicates remain `UNVERIFIED`. | `connectivity.c`; `tests/test_connectivity.c`; CTest `copper_connectivity_tests`. |
| R4-BOARD-HASH-V3-GEOMETRY-01 | Canonical optimizer board hash V3 includes trapezoid delta, arc control points, filled-zone vertices and supported custom-pad primitive geometry so geometry-only edits invalidate optimization evidence. | `optimization_loop.c`; `tests/test_optimization_loop.c`; CTest `copper_optimization_tests`. |
| R2-KICAD-DUP-SYMBOL-01 | KiCad symbol-library parsing now rejects duplicate top-level symbol names rather than allowing ambiguous first-match resolution. | `tests/test_catalogue_assets.c`; CTest `copper_catalogue_asset_tests`. |
| R2-PINMAP-ONE2ONE-01 | Catalogue asset validation now rejects missing/duplicate logical terminals, duplicate symbol pin identities, one physical pad assigned to different pins, and one pin assigned to multiple pads. Legitimate repeated pins across distinct units may still share a package pad. | `tests/test_catalogue_assets.c`; CTest `copper_catalogue_asset_tests`. |
| R2-COMPANION-ARRAY-01 | Companion verification rejects a nonzero connection count with a null connection array before searching it. | `tests/test_r2_verification.c`; CTest `copper_r2_verification_tests`. |
| R4-DEVICE-R-FIXTURE-01 | Replaced the reduced synthetic `Device:R` catalogue fixture with the KiCad 9.0.6 symbol definition captured in the supplied production schematic. Corrects reference/value placement, blank library-level footprint property, `R_*` filter, body rectangle, pin labels and ±3.81 mm pin geometry. Added fixture attribution/license notice. The actual catalogue part retains its explicit 0603 footprint mapping; the generic symbol no longer guesses one. | `tests/test_kicad_design_compiler.c`, `tests/test_catalogue_assets.c`, fixture symbol files under `tests/fixtures/catalogue_resolution/`; CTest `copper_kicad_design_compiler_tests` and `copper_catalogue_asset_tests`. Native KiCad 9.0.6 ERC for this refreshed fixture still needs a local rerun. |
| KICAD-C-WRITER-01 | Added a native C KiCad schematic/PCB/project writer for the supported structured-intent subset; generation is deterministic and both native files round-trip through Copper's parsers. Not yet verified by native `kicad-cli`. | `tests/test_kicad_design_compiler.c`; CTest `copper_kicad_design_compiler_tests`; `tests/run_kicad_design_compile_cli.cmake`; CTest `copper_native_kicad_generation_cli`. |
| R1-REPORT-VERDICT-01 | Added five finding verdicts, stable default reason codes, severity and deterministic reason-code summaries in TXT/JSON. | `tests/test_dfm.c`; CTest `copper_dfm_tests`. |
| R1-DFM-NA-01 | Empty-object checks that have complete supported coverage now report `NOT_APPLICABLE / NO_ELIGIBLE_OBJECTS`; unimplemented geometry checks remain `UNVERIFIED / CHECK_NOT_IMPLEMENTED`. | `tests/test_dfm.c`; CTest `copper_dfm_tests`. |
| R1-CONNECTIVITY-01 | Added exact supported-geometry per-net connected-component analysis for pads, straight tracks and plated vias. Disconnected required pads and orphan copper islands FAIL; unsupported electrical geometry is reasoned UNVERIFIED. | `tests/test_connectivity.c`; CTest `copper_connectivity_tests`; CLI smoke `tests/run_kicad_design_compile_cli.cmake` / CTest `copper_native_kicad_generation_cli`. |
| R1-SINGLETON-POLICY-01 | Functional/power singleton nets FAIL; test-point/reserved singleton nets PASS with warning; unspecified singleton nets remain UNVERIFIED. | `tests/test_connectivity.c`; CTest `copper_connectivity_tests`. |
| R1-TESTPOINT-ORPHAN-01 | A permitted test-point singleton cannot hide a disconnected orphan copper island on the same net; orphan copper still FAILS connectivity. | `tests/test_connectivity.c`; CTest `copper_connectivity_tests`. |
| R1-DFM-COVERAGE-NA-01 | Empty-object rules report NOT_APPLICABLE only when the board has no imported geometry outside the checkers' supported coverage; otherwise they remain UNVERIFIED. | `tests/test_dfm.c`; CTest `copper_dfm_tests`. |
| R1-GEOMETRY-OVERFLOW-01 | Connectivity pad geometry now guards coordinate addition/subtraction and computes round-rectangle radius without signed 64-bit multiplication overflow. | `tests/test_connectivity.c`; CTest `copper_connectivity_tests`. |
| R2-CATALOGUE-V1-COMPAT-01 | The schema-2 parser continues to accept schema-1 catalogues and leaves new selector/spec/companion fields explicitly absent. | `test_R2_01_catalogue_v1_backward_compatibility`; CTest `copper_catalogue_asset_tests`. |
| R2-CATALOGUE-PIN-SPECS-01 | Schema-2 per-pin roles, signed voltage/current limits, source provenance and companion-metadata status are parsed and range-checked. | `test_R2_02_catalogue_v2_pin_specs_and_provenance`; CTest `copper_catalogue_asset_tests`. |
| R2-KICAD-INHERITED-PINS-01 | Derived symbol pins are resolved parent-first, with child override by exact number/unit/body-style identity; missing parents and cycles fail closed. | `test_R2_03_symbol_inheritance_effective_pins`; CTest `copper_catalogue_asset_tests`. |
| R2-KICAD-UNIT-MAP-01 | Symbol-to-pad validation requires unit/body-style selectors whenever a pin number has multiple effective matches. | `test_R2_04_multi_unit_mapping_requires_selectors`; CTest `copper_catalogue_asset_tests`. |
| R2-TOPOLOGY-PIN-SPEC-01 | Topology terminals retain functional pin roles, selectors, numeric limits and provenance as a separate record from KiCad electrical pin type. | `test_R2_05_topology_preserves_pin_electrical_metadata`; CTest `copper_topology_tests`. |
| R2-PIPELINE-PIN-SPEC-01 | The design pipeline carries catalogue pin specifications into generated topology without inventing missing KiCad electrical types. | `test_R2_06_pipeline_carries_catalogue_pin_specs`; CTest `copper_design_pipeline_tests`. |

## Current open items (supersedes earlier phase checklists below)

- Historical B01–B03, B09, B11 and B14 still lack original report/reproducer-to-test evidence; do not claim their historical fixes are independently proven by this audit. B04–B08, B10, B12 and B13 retain historical changelog claims but not a complete one-to-one modern regression mapping.
- Run the exact merged source with MSVC 2026, `/W4 /WX`, the configured Windows SDK and full CTest. The Linux 33/33 results and static `test_msvc_source_hygiene` do not prove a Windows build.
- Run `tests/run_R4_kicad_acceptance.cmake` against real KiCad 9.0.6 output. The report classifier and S-expression import flow are tested with controlled fixtures, but were not executed with `kicad-cli` in this environment.
- Run the optional `copper_ngspice_divider_differential` when ngspice is installed. It was not registered in this Linux audit because ngspice was unavailable.
- R1 supported geometry limits remain: no independent zone refill/thermal engine; rational/fractional-centre arcs, Beziers/unknown custom primitives, non-cardinal trapezoids and full cross-geometry DFM still fail closed.
- R2 still needs broader actual KiCad ERC comparisons, a complete human-review lifecycle for externally sourced/user-authored parts, final companion insertion policy, real placement-coordinate distance checking and a fabrication-readiness gate.
- R3 still needs broader physical/manufacturing/BOM/cost requirement types and complete preservation of all assumptions/clarifications/provenance through native artifact generation.
- R4 still needs cross-platform Windows/Linux reproducibility comparison and a complete release manifest binding source/library/catalogue/fabrication-rule/toolchain provenance. The parity checker is a bounded mapped-pin/pad/net checker, not a universal formal equivalence proof.
- Legacy Python/reference utilities remain in the source tree as migration material; their deletion/retirement is not part of this R1–R4 closeout.

## Historical R4 first integration batch record

The following entries record the earlier integration increment. Their old evidence notes are historical and are superseded by the 2026-12-03 current closeout status above.

| ID | Change | Regression evidence |
|---|---|---|
| R4-01 | Compiler-v1 canonical design SHA-256 includes normalized intent fields and selected asset definitions; raw intent hash remains provenance only. Sort component references and mapped pins before generation. | `test_R4_01_02_03_04_reproducibility` |
| R4-02 | Native schematic/board read-back gate compares parsed trees and selected model fields, pad/net mappings and schematic labels/no-connects before writing generation manifest. | `test_R4_01_02_03_04_reproducibility` and `copper_kicad_design_compiler_tests` (positive fixtures; mismatch injection not yet covered) |
| R4-03 | Path-independent generation manifest v3 records output hashes and distinguishes missing oracle/rules/catalogue/library metadata from a verified release. | `test_R4_01_02_03_04_reproducibility` |
| R4-04 | Footprint-instance graphics and pad UUIDs cannot reuse copied library UUIDs; bounded reference/pin paths prevent truncation. Empty non-null net names rejected. | `test_R4_01_02_03_04_reproducibility` (UUID regression); dedicated length/empty-net rejection tests included in same script. |

The older registry rows remain historical. Do not treat older open-item prose as a current exhaustive inventory. See `R4_BATCH_AUDIT.md` for current scope.
