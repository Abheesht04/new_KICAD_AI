# Routing: from geometric pathfinding to physics-constrained optimization

## Current implementation boundary

Copper's current `copper_route_astar()` is a deterministic eight-neighbour grid search. Its search cost is octile grid distance (10 for orthogonal steps, 14 for diagonal steps), while geometry checks reject blocked segments using board geometry, track widths, and clearance. It is a constrained path finder, not a physics optimizer.

The current optimization loop evaluates DFM and an optional deterministic physics callback for each board candidate. That callback can report failures, unverified evidence, and a scalar objective. However:

- A route candidate currently contains the one path produced by A*; it does not generate a family of electrically distinct route alternatives.
- The physics callback evaluates the resulting board, rather than supplying per-edge or per-state costs during route search.
- The developer ranking helper orders several geometric/DFM metrics ahead of the optional physics objective.
- A callback objective is therefore not, by itself, evidence that the route search optimized electrical or thermal physics.

Keep A* as an optional feasible-path proposal mechanism if useful, but do not describe its shortest-grid-path result as optimal PCB routing.

## Proposed architecture

Separate hard admissibility from soft objective optimization.

### 1. Hard physical and manufacturing constraints

Reject candidates before objective ranking if they violate supported hard constraints:

- Copper clearance, trace width, board-edge clearance, via dimensions, layer restrictions and keepouts.
- Pad escape feasibility, obstacle geometry, legal transitions between copper layers, and connectivity.
- Structural board validity and supported-geometry requirements.
- Explicitly configured fabrication rules and their provenance/freshness.

An unknown or unsupported geometry case is `UNVERIFIED`, not free space.

### 2. Route candidate generation

Generate multiple distinct candidate paths/topologies, not just one shortest path. Candidate generation can combine:

- Visibility/obstacle-graph paths and bounded grid search.
- Different layer assignments and via-transition placements.
- Alternative escape directions from pads and endpoint ordering for multi-terminal nets.
- Rip-up/reroute and negotiated congestion for competing nets.
- Existing tracks and zones as electrical/physical context.

A* may be one candidate generator among several; it is not the objective function.

### 3. Physics and electrical evaluation

For each hard-feasible candidate, extract a candidate-specific electrical representation. Evaluate only metrics supported by implemented models, for example:

- Conductor resistance using actual trace length, width, copper thickness and temperature-dependent material properties when those inputs are known.
- I²R loss and voltage drop using solved branch currents, not route length as a proxy.
- Current density and thermal rise only when the thermal model, boundary conditions, stackup and material data are sufficiently specified.
- Parasitic inductance/capacitance only where geometry extraction is validated for the structure being evaluated.
- Via count and layer transitions as explicit manufacturability/engineering penalties, not substitutes for a field solver.

If required current, stackup, copper thickness, ambient/thermal boundary conditions or model data are missing, mark the affected metrics unverified. Do not silently substitute optimistic defaults.

### 4. Deterministic multiobjective selection

Use hard constraints as gates, then compare feasible candidates using an explicit vector such as:

`[I²R loss, worst voltage drop, peak temperature, via count, congestion, copper area, route length]`

Only include metrics actually measured by available solvers. Normalize with documented engineering limits, preserve units and uncertainty, and use either a documented weighted objective or Pareto-front selection. Avoid arbitrary unit mixing. Keep the decision policy and solver/model version in the evaluation hash so evidence cannot be reused after model changes.

### 5. Iterative closure

After selecting a candidate:

1. Apply it to a cloned board.
2. Run structural validation and Copper DFM.
3. Run KiCad ERC/DRC and schematic/PCB semantic parity.
4. Extract the post-layout electrical network and rerun MNA.
5. Compare against the original intent requirements and baseline operating point.
6. Accept only with explicit evidence; otherwise reject or generate new candidates.

## Development order

1. Finish real catalogue identities and KiCad library fidelity.
2. Make the native KiCad ERC/DRC/parity evidence workflow repeatable for every candidate.
3. Add placement and route geometry candidate generation with explicit unsupported-geometry failures.
4. Add validated copper resistance / voltage-drop extraction and use it as the first physics objective.
5. Add thermal evaluation only after stackup and thermal boundary data are modeled.
6. Add multiobjective candidate selection and rip-up/reroute.

This document is an architectural plan, not a claim that the physics-aware router or thermal optimizer has already been implemented.
