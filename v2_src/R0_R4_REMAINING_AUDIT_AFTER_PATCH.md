> **Historical audit — superseded 2026-12-03:** This document predates the latest user-uploaded `v2_src (4).zip` and the closeout work in this delivery. Its recommendations/status tables are not authoritative for current R1–R4 completion. Use [`AUDIT_REPORT.md`](AUDIT_REPORT.md) and [`BUG_REGISTRY.md`](BUG_REGISTRY.md) for current status.

# Copper R0-R4 implementation and remaining-work audit

Audit date: 2026-12-01 (R1 geometry closeout update)  
Source basis: the latest owner-uploaded `v2_src (2)(6).zip`, with the changes in this package applied to an isolated copy. The owner's Windows working tree was not modified.  
Target platforms for this delivery: **Windows and Linux**. macOS is explicitly out of scope and has no claim of support or validation here.

## Executive summary

This package closes several concrete hygiene, geometry-performance and catalogue-validation defects, but it does **not** close R0-R4 as complete engineering phases.

Changes implemented in this audit:

- Refreshed the two catalogue-resolution `Device:R` fixtures to the KiCad 9.0.6 definition captured in the owner-supplied production schematic. This removes the prior synthetic symbol metadata mismatch and corrects the library-level footprint default/filter semantics.
- Hardened KiCad symbol parsing against duplicate top-level symbol names.
- Hardened symbol-pin-to-footprint-pad qualification to reject duplicate logical terminals, duplicate symbol-pin identities, one pin number mapped to multiple pads, and different pin numbers mapped to the same physical pad. Repeated unit definitions may share a package pad where the selected identity is distinct and the physical pin number is the same.
- Hardened companion verification against a nonzero connection count with a null connection-array pointer.
- Replaced the normal connectivity all-pairs geometry scan with deterministic BVH broad-phase candidate generation and exact same-net/common-layer intersection checks. Per-net component-root counting now uses mark arrays. The extreme-coordinate case retains an exact brute-force fallback when the BVH cannot safely be built.
- Added a dedicated SPICE include-root CTest for valid in-root includes, relative parent traversal, absolute-path escapes and Linux symlink escapes.
- Updated the test index, bug registry, fixture attribution, cleanup policy and whole-tree source manifests.

## Validation performed in this environment

Environment: Debian Linux x86-64, GCC 14.2.0, CMake 3.31.6.

| Validation | Result |
|---|---:|
| Original archive baseline, before this patch | 25/25 CTests passed |
| Updated GCC Debug build and complete CTest suite | 26/26 passed |
| Updated GCC ASan + UBSan + leak-detection build and complete CTest suite | 26/26 passed |
| Clang 17 Debug build and complete CTest suite | 26/26 passed |
| GCC `-fanalyzer` on geometry/board/connectivity/DFM/hash modules | No diagnostics |
| New SPICE filesystem regression | Passed in Linux test suite, including symlink escape |
| New R2 catalogue/pin-map regressions | Passed in Linux test suite |
| Connectivity regression suite after BVH broad phase | Passed in Linux test suite |
| Source manifest/checksum consistency | Regenerated and checked in this package |
| Fresh full-source ZIP extraction, clean configure/build and complete CTest | 26/26 passed |
| Windows/MSVC build of this exact final source snapshot | **Not run here; owner-side rerun required** |
| KiCad 9.0.6 native ERC/DRC on the refreshed fixture | **Not run here** |
| ngspice differential | **Not run here** |

The owner reported a Windows/MSVC 26/26 CTest run after the earlier arc-to-segment increment and a prior two-net routed KiCad 9.0.6 board with Copper connectivity 2/2 PASS and DRC 0 violations / 0 unconnected pads. Those are owner-reported results for earlier source states, not verification of this exact final snapshot. The last routed-board DRC command shown did not include `--schematic-parity`.

## R0 — hygiene and build truth

### Completed in this package

- Active CMake, CTest and product paths are native C; Python files are not used as product/runtime dependencies and the Python test is not registered in CTest.
- Added `copper_spice_fs_tests` as a 26th always-registered CTest. Windows covers lexical path containment; Linux additionally covers symlink escapes.
- Updated `tests/TEST_INDEX.md` to include all 26 always-registered tests and their principal coverage.
- Updated `BUG_REGISTRY.md` with the regressions proven in this audit and corrected stale O(N²) wording.
- Regenerated `MANIFEST.txt`, `manifest.json` and `SHA256SUMS.txt` for the actual source snapshot. Build directories and compiler artifacts are excluded.
- Preserved unmapped historical bug IDs instead of fabricating evidence for B01-B14.

### Still open

1. Run this exact 26-test full-source snapshot on Windows/MSVC with `/W4 /WX /fp:strict`; the owner-reported 26/26 run predates the final zone/custom-pad/fractional arc closeout.
2. Map B01-B03 to their original reports and current dedicated tests. Obtain the missing original reports/reproducers for B09, B11 and B14. Re-establish dedicated regression evidence for the historical B04-B08, B10, B12 and B13 fixes.
3. Add a maintained Windows CI job and record compiler/CMake/SDK versions as release evidence.
4. Finish the local KiCad 9.0.6 acceptance of native C output before deleting the three legacy Python reference files. The active C path is Python-free; the files remain solely because feature parity for optional legacy helper behavior has not been formally retired or ported.
5. Keep source manifests regenerated whenever source/docs change. Do not add build directories, `.obj`, `.o`, `.exe`, `.pdb`, `.ilk` or Python cache directories to a source release.

### Follow-up implementation increment (2026-12-01)

- Added KiCad trapezoid pad geometry to board parsing, validation, conservative AABB generation and exact cardinal-rotation connectivity. `rect_delta` is applied at full magnitude to pad corners, matching KiCad's `TransformTrapezoidToPolygon` implementation.
- Added parser, AABB, malformed-delta and connectivity regressions for both delta axes.
- At this intermediate milestone, the optimizer board identity was bumped to `COPPER-BOARD-SHA256-V2` and included trapezoid delta coordinates. The subsequent geometry closeout below supersedes V2 with V3 and includes all currently represented arc/zone/custom-pad geometry.
- Validation after this increment: GCC Debug 26/26 and ASan/UBSan with leak detection 26/26. Windows/MSVC and native KiCad 9.0.6 validation of this specific increment remain pending.

## R1 — physical geometry, connectivity and DFM

### Implemented and regression-tested in the current source snapshot

- Connectivity uses the deterministic G2 BVH as a broad phase and exact narrow-phase predicates for supported same-net/common-layer conductive objects. DSU root counting uses per-net mark arrays; extreme-coordinate BVH limitations retain an exact fallback rather than dropping candidates.
- Filled KiCad `filled_polygon` islands are parsed, retained per copper layer and represented as conductive polygon objects. Tests cover pad-to-zone connectivity, arc-to-zone interior contact, separated islands, layer separation and unfilled/legacy zones remaining `UNVERIFIED`.
- The supported custom-pad primitive subset includes filled polygons/rectangles/circles and stroked lines, polygon/rectangle boundaries, circles and three-point arcs. Primitives contribute to connectivity, AABBs and canonical board hashing. Fixture tests verify filled polygon, line capsule, circle and arc parsing. Bezier/unknown primitives and unsupported anchors remain `UNVERIFIED`.
- Trapezoid `rect_delta` is retained and applied at full magnitude using KiCad's corner transformation for exact cardinal rotations; malformed and degenerate deltas are rejected. Non-cardinal trapezoid rotations remain `UNVERIFIED` rather than approximated.
- Circular arcs are reconstructed from start/mid/end only when their circumcentre is exactly representable in integer nanometres. Finite-width predicates cover arc-to-circle/via, segment/capsule, quad/polygon, rounded rectangle, and arc-to-arc.
- Arc-to-arc supporting-circle intersections use symbolic radical-direction comparison. Fractional-nanometre intersection points can be resolved without rounding when the integer circumcentres and angular tests are exactly decidable. Fractional circumcentres and ambiguous range/sign cases remain `UNVERIFIED`.
- The R4 optimizer board hash domain is `COPPER-BOARD-SHA256-V3`. Regressions verify that changes to trapezoid delta, filled-zone vertices, custom-pad primitive geometry and arc control points change the board identity.
- Owner-provided debug statements in geometry/connectivity tests have been retained.

### Still open / intentionally fail-closed

1. Exact support for arcs whose circumcentre is fractional in nanometres. This needs a rational-centre arc type and exact predicates; current `G2Arc` remains integer-centred.
2. KiCad custom-pad Bezier curves, unknown primitives and pad shapes whose exact copper geometry is not represented. These remain `UNVERIFIED`.
3. Non-cardinal trapezoid rotations. The board AABB can be conservatively bounded, but connectivity does not currently have an exact transformed polygon representation compatible with KiCad's physical coordinates.
4. DFM clearance across the complete mix of pads, zones, custom primitives, arcs, board-edge arcs and imported geometry. Existing track-clearance coverage is partial and must remain `UNVERIFIED` when other relevant object classes are present.
5. Independent zone-fill reconstruction, including thermal relief, fill priority, clearance cutouts and refill behavior. Copper currently consumes KiCad's stored filled polygons as the authoritative imported fill, and deliberately marks unfilled/legacy fill data incomplete.
6. Native KiCad 9.0.6 differential validation on a larger real-board corpus, plus dense-overlap and large-zone BVH stress benchmarks. The fixture corpus added here is targeted regression coverage, not broad corpus acceptance.

Unsupported cases above are not claimed as complete. The analyzer preserves `UNVERIFIED` for those cases, rather than making a false connectivity `PASS`.

### Current Linux validation

- GCC 14.2 Debug: 26/26 CTests passed.
- GCC 14.2 ASan/UBSan with leak detection: 26/26 CTests passed.
- Clang 17 Debug: 26/26 CTests passed.
- Focused board geometry, connectivity and optimization tests: passed.
- Exact final snapshot has not yet been run through Windows/MSVC or native KiCad 9.0.6 ERC/DRC in this environment.

## R2 — catalogue, symbols, footprints and electrical qualification

### Completed in this package

- The `Device:R` test fixture now matches the KiCad 9.0.6 symbol entry embedded in the supplied production schematic: correct pin geometry, body rectangle, pin-name metadata and reference/value positions.
- Its library-level `Footprint` default is blank and its footprint filter is `R_*`. A wildcard search filter is not a package selection. Actual part/catalogue entries may and do retain explicit package assignments such as `Resistor_SMD:R_0603_1608Metric`.
- Duplicate top-level KiCad symbol names are rejected rather than resolving ambiguously by first match.
- Pin maps reject missing identifiers, duplicate logical terminals, repeated selected symbol pin identities, different pin numbers assigned to one footprint pad, and one symbol pin number assigned to multiple pads.
- Companion verification rejects malformed connection-array storage before dereferencing it.

### Still open

1. Run the refreshed `Device:R` fixture through native KiCad 9.0.6 load/ERC and rerun production ERC/netlist export. This environment did not have KiCad CLI.
2. Expand pin-map qualification across multi-unit, alternate body-style, stacked pins, NC pins, hidden power pins, duplicate pin numbers and real catalogue/footprint corpus cases.
3. Add native KiCad ERC differential cases for input/output/power/passive/open-collector/open-emitter and bidirectional pin conflict rules. Copper's current conflict policy is conservative, not a complete replacement for KiCad ERC.
4. Complete real user-authored part and external source provenance review/confirmation flows.
5. Resolve `CopperDesignPipelineOptions.verify_netlist` opt-in policy and test all intended pipeline call paths.
6. Complete required-companion behavior: missing/ambiguous/duplicate companions, rating and return-net verification, and a documented decision on automatic insertion versus rejection.
7. Implement physical `max_distance_nm` verification when placement coordinates are available through R7. It must remain `UNVERIFIED` before placement.
8. Require qualified part assets, companion checks and required electrical verification in the final fabrication-readiness gate.

## R3 — engineering intent and deterministic pipeline (audit; no R3 implementation change in this package)

### Present in the supplied source

- Structured English-only intent JSON parser with canonical engineering units and range checking.
- Readiness/clarification/assumption gates.
- Adapter into the deterministic Copper design and topology pipeline.
- DC requirement evaluation and existing AC/transient evaluator code paths.
- Design State revisions, events and evidence lifecycle.

### Still open

1. Build standalone end-to-end AC and transient regression fixtures, including expected waveforms/measurements and failure conditions.
2. Connect the resolved R3 design/topology into the native C KiCad compiler through a typed adapter. The current native compiler accepts its compiler-v1 structured-intent schema; it is not yet the full R3 engineering-intent schema.
3. Preserve assumptions, clarifications, provenance and readiness gates through native artifact generation.
4. Add a real English prompt-to-structured-intent benchmark. The C core does not contain an LLM; an external model must remain an untrusted proposal source.
5. Add placement/manufacturing/post-layout requirement evaluators as R1/R6/R7/R8 capabilities become available. Unsupported requirements must remain UNVERIFIED.

## R4 — canonical identity, native generation and evidence (audit; no R4 implementation change beyond Device:R fixture alignment)

### Present in the supplied source

- Compiler-v1 canonical design identity over a supported subset of intent and selected asset definitions.
- Deterministic identifier generation and ordering for that subset.
- Native C `.kicad_sch`, `.kicad_pcb`, `.kicad_pro` output and Copper parser read-back.
- Generation manifest schema v3 with output hashes, canonical/raw input identities and explicit missing external-oracle metadata.
- Root-sheet-qualified PCB net names (`/VIN`, `/GND`) matching the native schematic hierarchy for the current single-root-sheet compiler output.

### Still open

1. Define semantic, storage, revision and evidence identities separately, including stable behavior across edits.
2. Extend canonical identity to all supported imported geometry, constraints, design rules and engineering state. Do not claim universal KiCad semantic canonicalization.
3. Add fault-injection tests proving the read-back gate rejects altered/mismatched parsed schematic and PCB models.
4. Make the native KiCad harness parse ERC/DRC JSON arrays and classify findings, not merely check JSON syntax and accept exit 0 or 5. Keep unrouted-fixture DRC unconnected findings distinct from parity/geometry failures.
5. Bind actual KiCad version, library hashes, catalogue version, fab-rule version and oracle report hashes into a release manifest. Unknown values must stay explicit/UNVERIFIED.
6. Run byte-identical or deliberately normalized Windows/Linux fixture comparisons. This package's Linux pass is not cross-platform evidence.
7. Re-run KiCad 9.0.6 acceptance after the corrected `Device:R` fixture is integrated.

## Recommended next implementation sequence

1. Run this exact full-source snapshot on Windows/MSVC and perform KiCad 9.0.6 ERC/DRC/netlist/parity acceptance on refreshed fixtures and a routed board.
2. Close R2 with a broader real-symbol/netlist corpus, native ERC differential cases, user-authored part provenance workflow, companion-selection policy and placement-dependent distance checks.
3. Implement the typed R3 resolved-design/topology to native compiler adapter; preserve upstream intent identity, assumptions, clarifications and verification provenance. Add standalone AC/transient end-to-end fixtures and an external English prompt benchmark.
4. Close R4 semantic/storage/revision/evidence identity separation, read-back fault injection, provenance-bound release manifests and Windows/Linux deterministic-output comparison.
5. Continue R1 only where explicitly listed above: rational-centre arcs, Bezier/unknown custom-pad primitives, non-cardinal trapezoid transforms, complete mixed-object DFM clearance, zone-fill recomputation semantics, and broad KiCad corpus/stress validation.

This package intentionally does not claim R0-R4 complete. It closes the specific regressions listed above, gives a clean and hash-verified source snapshot, and records the exact evidence still required.
