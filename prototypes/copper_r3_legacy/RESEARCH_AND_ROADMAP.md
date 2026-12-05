# Copper R5–R9 research notes and recommended engineering additions

This document separates externally verified format/tool facts from proposed Copper capabilities. It does not claim that the roadmap items below are already implemented.

## 1. R5 — DRC intelligence

### Verified tool facts

KiCad's DRC report model includes a schema URI, source board, date, KiCad version, coordinate units, three distinct finding arrays (`violations`, `unconnected_items`, `schematic_parity`), included severity inventory, and ignored-check inventory. A violation includes type, description, severity, affected items, optional position, layer, exclusion status, and comment. Affected items contain UUID, description, and position. These details justify preserving the report domains and object identities separately rather than reducing the output to a count.

KiCad board-wide constraints are absolute minimums; a more-specific netclass or custom rule can impose a stricter value but cannot relax a global minimum. Copper's mapping must therefore distinguish native board constraints from custom-rule conditions and checks that KiCad cannot express equivalently.

### Add next

1. **Profile-to-rule provenance:** each selected fabrication rule should record fabricator profile version, rule ID, source data, units, threshold, layer scope, object scope, and effective KiCad mapping.
2. **Rule semantic equivalence:** compare the same objects, geometry definition, layer scope, measurement convention, and threshold—not just similarly named rule types.
3. **KiCad execution provenance:** record CLI arguments, executable version/hash, board/project hashes, return code, report hash, enabled severities, excluded rules, and ignored checks.
4. **Rule families:** cover copper clearance/width, via and annular ring, drill size/spacing, copper-to-hole/edge, mask sliver/opening, silkscreen-to-mask, board outline, and copper-to-copper geometry. Each mapping remains unverified until scope and semantics are proven.
5. **Corpus:** generated pairs for below/equal/above threshold, layer variation, same/different net, object-type variation, excluded checks, and malformed/unavailable geometry.
6. **Agreement statistics:** publish precision-like and recall-like rates per rule, critical false negatives, unverified count, and score denominator. Do not publish a single percentage without the eligible-rule coverage.

## 2. R6 — Manufacturing data and CAM verification

### Verified format facts

Ucamco currently publishes Gerber Layer Format Specification Revision 2026.05, its PEG grammar, and a matching Gerber test-file archive. The published page identifies the specification and official test corpus as 19 May 2026 downloads. Gerber must be treated as a modal image format: command order, aperture state, interpolation, transformations, and dark/clear polarity all affect the final image.

Ucamco also publishes an XNC specification and Gerber Job File schema. These are relevant companion formats for drill and job/layer metadata. KiCad's current documentation also lists IPC-2581 and ODB++ output workflows, making them possible future interchange routes, but they are not substitutes for validating the selected manufacturing package.

### Add next

1. **Official compliance corpus:** download and run the Ucamco 2026.05 test archive; classify every test as PASS, PARTIAL, or UNSUPPORTED with source-offset diagnostics.
2. **Aperture macro evaluator:** implement standard primitives, variables, expressions, and macro-local exposure/polarity with deterministic integer/fixed-point math.
3. **Aperture blocks and step-repeat:** preserve nested scope, transform inheritance, repeat counts, and operation ordering.
4. **Image composition:** implement a robust dark/clear Boolean artwork evaluator. The ordered stream is only the parse representation; manufacturing comparison needs a composed image/region representation.
5. **X2/X3 and Job metadata:** validate file-function, part, layer, aperture/object attributes, stackup/job associations, and missing/duplicate layer files.
6. **Drill correlation:** correlate Excellon/XNC hits with pads/vias, distinguish plated/non-plated holes, validate tool sizes, drill slots, offsets, finished hole size, and layer spans.
7. **Manufacturing package validator:** require expected copper, mask, paste, legend, outline, and drill files based on the board profile; compare their geometry to the canonical Board within explicit tolerances.
8. **Artifact DFM:** add copper-to-outline, drill-to-copper, mask opening/sliver, paste coverage, legend clipping, panelization, and route/tab checks where the manufacturing process requires them.

## 3. R7 — Physical synthesis and routing

### Add next

1. **Constraint model:** net classes, per-net widths/clearances, keepouts, board edges, zones, differential pair rules, length constraints, via restrictions, and layer preferences.
2. **Multilayer graph:** use an explicit physical stackup with allowed transitions and via costs; never infer layer order only from enum values if board stackup can differ.
3. **Negotiated congestion:** route nets in priority order, retain congestion costs, rip up and reroute affected nets, and detect stagnation.
4. **Differential pairs:** route coupled traces with gap, skew/length limits, layer transitions, and matched via structures.
5. **High-speed constraints:** controlled impedance and return-path continuity should use stackup dielectric/copper data; a geometric router alone cannot validate impedance.
6. **Objective separation:** mandatory DRC/manufacturing/connectivity constraints are hard feasibility gates. Route length, via count, congestion, estimated voltage drop, and manufacturability are objectives; do not let a weighted score compensate for a hard violation.
7. **Candidate immutability:** every candidate must have a distinct design revision/hash and preserve the source board; verification results attach to candidate revisions.

## 4. R8 — Electrical physics and topology

### Critical topology rule

An object-contact graph is not an electrical resistor graph. An interior intersection must produce an exact junction locus and split both conductors into branches. Until this is done, the contact remains unresolved and the electrical graph cannot be marked complete.

### Add next

1. **Exact junction kernel:** exact rational/integer predicates for segment intersections, collinear overlap endpoints, arc/segment intersections, and pad/via contacts. Store junction locations without floating-point snapping; reject non-grid-exact results or preserve rational coordinates.
2. **Conductor segmentation:** split tracks at every proven junction; maintain source-object interval provenance for each branch.
3. **Stackup as shared source of truth:** layer order/z-position, copper thickness, dielectric thickness, dielectric constant, loss tangent, material conductivity, temperature coefficient, finish, via plating thickness, finished drill size, and board thickness. The current physics config has per-layer copper thickness and a bulk material model, but R5–R9 need one shared stackup object.
4. **Pad/via plating resistance:** use real finished-hole and plating geometry. A layer-transition chain gives topology only; it does not establish barrel resistance without plating and material inputs.
5. **Copper zones:** develop a sheet-conductance mesh or validated reduced-order network for zone spreading/current distribution. Do not treat a filled polygon as a zero-ohm conductor.
6. **MNA assembly:** assemble conductance matrix from branches and current injections. Require an explicit reference/ground node or terminal boundary condition; do not silently ground an arbitrary node.
7. **Validation:** compare simple series/parallel ladders and branched networks against analytical solutions and ngspice; include mesh-refinement studies for zone models.
8. **Thermal/electrothermal loop:** temperature-dependent resistivity, Joule heating, and thermal boundary conditions before claiming ampacity or temperature limits.
9. **High-frequency extension:** DC resistance is not enough for controlled-impedance or high-speed signoff. Add parasitic L/C and return-path models or clearly route those checks to a field solver.

## 5. R9 — Engineering workflow and evidence

### Add next

1. **Revision-bound evidence:** every result references design revision, source artifact hash, configuration hash, board object references, tool name/version/hash, command line, timestamp, and result hash.
2. **Dependency invalidation:** edits to geometry, stackup, fabrication profile, or tool configuration invalidate only dependent evidence, but must invalidate all evidence that used those inputs.
3. **Stage gates:** R5/R6 checks, R7 route result, and R8 electrical analysis must each expose PASS/FAIL/UNVERIFIED/PARTIAL; later phases cannot upgrade an upstream UNVERIFIED result into PASS.
4. **Reproducibility bundle:** source design, staged KiCad project, DRC report, Gerber/Excellon/XNC files, parsed artifact manifest, differential results, electrical solve inputs/outputs, and SHA-256 manifest.
5. **Human review:** preserve unresolved findings, ignored rules, unsupported geometry, and acceptance exceptions as first-class records.
6. **Interchange:** evaluate IPC-2581 or ODB++ for structured downstream manufacturing/assembly exchange after the Gerber/Excellon pipeline is stable.

## 6. Standards and references

- Ucamco, Gerber Layer Format Specification Revision 2026.05, PEG grammar, and official test files: https://www.ucamco.com/en/guest/downloads/gerber-format
- Ucamco, XNC Format Specification Revision 2021.11 and Gerber Job File Schema: same downloads page.
- KiCad DRC report model and JSON field definitions: https://docs.kicad.org/doxygen/namespaceRC__JSON.html
- KiCad DRC report writer: https://docs.kicad.org/doxygen/drc__report_8cpp_source.html
- KiCad board-wide constraints and custom design rules: https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html (use the KiCad 9 documentation matching the supported deployment when validating 9.0.6).
- IPC standards families relevant to design, qualification, acceptance, assembly, electrical test, and structured data transfer are catalogued by IPC: https://www.ipc.org/standards. Relevant families include IPC-2221, IPC-6012, IPC-A-600, IPC-9252, IPC-2152, and IPC-2581. Obtain the applicable licensed/current revision and customer/fabricator amendments before encoding numeric limits.

Numeric manufacturing limits must come from the selected fabricator's controlled profile or an applicable licensed standard/customer requirement; do not copy generic values from examples into a production rule profile.
