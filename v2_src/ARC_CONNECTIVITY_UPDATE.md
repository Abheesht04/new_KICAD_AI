> **Validation addendum — 2026-12-03:** Geometry implementation details below remain useful, but the older 26-test validation counts are historical. The current uploaded `v2_src (4).zip` plus closeout overlay passes 33/33 CTests under GCC Debug, Clang Debug and GCC ASan/UBSan with leak detection. See [`AUDIT_REPORT.md`](AUDIT_REPORT.md) for current R1 limits and owner-side acceptance steps.

# R1 Geometry Closeout — Arc, Zone and Custom-Pad Connectivity

Date: 2026-12-01  
Target platforms: Windows and Linux  
macOS: out of scope for this development cycle.

## Source and integration basis

This is the complete Copper source tree based on the previously audited R0–R4 source, the owner-supplied geometry/connectivity files, and the subsequent code-along changes. Owner-added test diagnostics in `tests/test_board_geometry.c` and `tests/test_connectivity.c` are intentionally retained.

## Implemented R1 geometry

### Circular arcs

- KiCad three-point arc reconstruction when the circumcentre is exactly representable in integer nanometres.
- Finite-width arc-to-circle contacts, including circular pads and plated vias.
- Finite-width arc-to-segment/capsule contacts, including straight tracks and oval pads.
- Arc-to-quad and arc-to-polygon contacts, including polygon interiors and boundary edges.
- Arc-to-rounded-rectangle contacts using the straight sides and finite quarter-circle corner boundaries.
- Arc-to-arc contacts for concentric sweeps and common-normal finite-width proximity.
- Supporting-circle intersections are evaluated symbolically with integer signed-magnitude/radical comparisons. This allows some fractional-nanometre intersection points to be resolved without rounding the point. Both finite sweeps are checked before joining conductors.
- If exact angular membership cannot be proved from the integer/radical bounds, the predicate returns `G2_ERR_UNSUPPORTED`; connectivity records `UNVERIFIED` rather than guessing.

### Filled copper zones

- KiCad `filled_polygon` islands are parsed and retained as board-coordinate polygons with their individual copper layer and island marker.
- Connectivity uses the already-computed filled polygons as conductive copper objects; it does not mistake the zone outline for filled copper.
- Same-layer pads, straight tracks, arcs, custom-pad primitives and other zone islands can connect through the filled polygon geometry.
- Separate islands remain separate components. A filled polygon on another copper layer does not connect a front-layer pad without a via.
- Unfilled zones, legacy `fill_segments`, malformed polygons and unsupported fill geometry remain `UNVERIFIED`.

### Custom pad primitives

The parser and board model support the following exact primitive subset when coordinates and strokes are representable:

- filled `gr_poly` and `gr_rect`;
- stroked `gr_line` and unfilled polygon/rectangle boundaries;
- filled `gr_circle` and stroked circular primitives;
- stroked `gr_arc` built from exact integer-centre three-point arcs.

Custom-pad anchor geometry and each primitive are included in connectivity, bounds and R4 board identity. Unsupported Bezier/unknown primitives, unsupported anchors and unresolved transforms keep the affected net `UNVERIFIED`.

### Trapezoid pads and rounded rectangles

- KiCad `rect_delta` is retained, applied at full magnitude to the corresponding pad corners, checked for degenerate geometry, and included in conservative AABBs and canonical board identity.
- Exact connectivity currently supports cardinal rotations. Non-cardinal trapezoid rotations remain `UNVERIFIED` because the current integer polygon model does not yet represent KiCad's transformed coordinates with a proven exactness bound.
- Rounded-rectangle pad interiors are supported for arc contact using the rounded-rectangle core, straight sides and corner arcs.

### R4 geometry identity

The optimizer board hash domain is `COPPER-BOARD-SHA256-V3`. It includes trapezoid deltas, arc track start/mid/end/width/layer/net, filled-zone polygon geometry and custom-pad primitive shape/stroke data. Regressions assert that changing a trapezoid delta, a filled-zone vertex, a custom-pad primitive vertex, or an arc midpoint changes the canonical board hash.

## Regression coverage

- KiCad filled-zone polygons are retained per copper layer.
- A filled zone connects two pads; disjoint fill islands fail; a zone on another layer does not connect front-layer pads.
- An arc connects to a filled-zone interior point.
- Custom-pad fixture parses filled polygons, capsules, circles and stroked arcs; the unsupported Bezier fixture remains incomplete.
- Arc-to-rounded-rectangle positive and negative cases.
- Arc-to-segment, capsule, polygon and arc-to-arc positive/negative cases.
- Fractional supporting-circle intersection points are resolved symbolically when finite sweeps can be proven; out-of-sweep intersections remain disconnected.
- Fractional arc circumcentres remain `UNVERIFIED`.
- Non-cardinal trapezoid rotations remain `UNVERIFIED`.
- R4 hash sensitivity to all newly represented geometry classes.

## Validation in this isolated source tree

Environment: Linux x86-64, GCC 14.2.0, Clang 17.0.

| Validation | Result |
|---|---:|
| GCC 14.2 Debug full CTest | 26/26 passed |
| GCC ASan + UBSan + leak detection full CTest | 26/26 passed |
| Clang 17 Debug full CTest | 26/26 passed |
| Focused geometry/connectivity/optimization tests | Passed |
| GCC `-fanalyzer` on geometry/board/connectivity/DFM/hash modules | No diagnostics |
| Fresh full-source ZIP extraction, clean CMake configure/build and CTest | 26/26 passed |

The final full-source ZIP was extracted into a fresh directory, configured and built from scratch with GCC 14.2; its full CTest suite passed 26/26. The current source was not built with the owner's Windows/MSVC toolchain in this environment. Native KiCad 9.0.6 ERC/DRC differential checks on the new zone/custom-pad/arc fixtures were also not run here. The owner's earlier 26/26 MSVC result predates the latest full geometry snapshot and must be rerun before claiming this precise source has passed Windows acceptance.

## Remaining R1 work — explicit and fail-closed

1. **Fractional arc circumcentres.** `G2Arc` stores an integer centre. A three-point arc whose exact centre is fractional nanometres is still rejected as unsupported. Supporting it requires a rational-centre arc representation and corresponding exact predicates.
2. **Bezier custom-pad primitives and other unknown pad shapes.** They remain incomplete/`UNVERIFIED`; they must not be flattened to arbitrary line segments without a conservative error bound.
3. **Non-cardinal trapezoid rotations.** They remain `UNVERIFIED` until a transformed polygon representation can match KiCad's physical coordinates with a proven error bound.
4. **Manufacturing DFM clearance.** Track-to-track checking is still partial. Pad/zone/custom/arc/board-edge clearance across the complete object set needs additional predicates and rule-specific tests; KiCad DRC remains the independent oracle.
5. **Zone semantics beyond imported fill islands.** Copper connectivity trusts the filled polygons stored in the KiCad file. It does not independently recompute zone fills, thermal spokes, priority, clearance cutouts or refill behavior.
6. **External corpus.** Run the PowerShell KiCad sample/board corpus against the installed KiCad 9.0.6 and compare Copper findings to native ERC/DRC JSON. Add disagreement fixtures and scale/stress benchmarks for dense BVH overlap and large zone polygons.

A Copper connectivity `PASS` proves only the supported physical objects in the imported board model. It is not a substitute for KiCad DRC or manufacturing sign-off.
