# Copper router capability review — supplied source archive

Reviewed `router.c`, `router.h` and `tests/test_router.c` from the supplied Copper source snapshot.

## Implemented and evidenced

- Deterministic single-layer 8-neighbour A* legacy path.
- Native weighted multilayer wavefront/Dijkstra route path, with via cost and via geometry checks.
- Explicit front/back copper layer selection; the `two_layer` ABI flag enables the multilayer wavefront path.
- Grid pitch, trace width, clearance, edge clearance, cell budget, expansion budget and segment budget controls.
- Net ordering and multi-terminal tree growth; starts from a short Manhattan terminal pair and connects remaining terminals to the current routed tree.
- Staged route results: planner keeps the input board immutable and emits generated tracks/vias separately.
- Tests demonstrate a top-layer copper wall causing legacy no-path, then a two-layer route crossing on B.Cu with two vias; another test covers a pad that is only reachable from the opposite layer and uses one via.
- Failed candidate tree edges are remembered and alternate tree edges can be attempted; source comment explicitly says this is without rip-up.

## Important limitations / fail-closed conditions

- The multilayer wavefront currently requires a rectangular board with exactly one supported rectangular edge outline.
- It returns UNVERIFIED for arc tracks, filled copper zones (non-keepout), custom pads and unsupported copper geometry.
- `wave_layers()` requires F.Cu and B.Cu and verifies the number of declared copper layers equals the supported layer list. Despite the generic `copper_layers <= 32` validation, the current layer enumeration stops at B.Cu; this is effectively a two-copper-layer router, not a general 4/6-layer router.
- No true rip-up-and-reroute: route-tree fallback tries alternate terminal tree edges, but does not remove/rip up previously routed nets and globally reroute them.
- No differential-pair coupled routing, impedance/stackup-aware width calculation, length matching/tuning, skew constraints, or high-speed topology constraints are evidenced in this router interface/implementation.
- No verified zone-spreading / plane-current geometry in the route collision model; filled zones are rejected by the wavefront path.
- Grid quantization means path legality and quality depend on grid pitch; final KiCad DRC and independent connectivity re-import remain mandatory.
- A `complete` route result only means all requested route connections were connected under the supported geometry model. It is not a signal-integrity, EMC, thermal, impedance or manufacturing verdict.

## Recommended use now

Use the native wavefront router for two-layer low/medium-speed boards with supported rectangular outline, simple pads and no filled zones during routing. Route before zone fill; refill zones in KiCad and rerun DRC/connectivity after routing. Treat unsupported geometry as UNVERIFIED/UNROUTABLE, never PASS. For 4-layer boards, controlled impedance, differential pairs, dense BGA escape or congestion-heavy boards, use KiCad/Freerouting/another specialist router as an external route engine and import/revalidate the result until Copper supports those constraints.
