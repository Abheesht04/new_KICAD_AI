> **Historical audit — superseded 2026-12-03:** The AC/transient and adapter status below refers to an earlier R3 source snapshot. The current `tests/test_r3_pipeline.c` includes AC/transient PASS/FAIL regression coverage; see [`AUDIT_REPORT.md`](AUDIT_REPORT.md) for current remaining R3 limitations.

# Copper source audit and R3 completion report

**Audit target:** base `v2_src (3)(1).zip` + `Copper_R2_Closeout_Files.zip` + the previous R3 bridge, inspected in that order.  
**Result:** R3 deterministic backend integration implemented in the current source tree.  
**Language scope:** English only. No Hindi/Tamil/multilingual handling, translation, or language detection is included.

## 1. Architecture found in the source

The repository already had the core of a deterministic EDA pipeline. The relevant flow is:

1. `design_intent.h/.c` — parse the canonical `CopperDesignIntent` graph (components, nets, connections, no-connects, legacy requirement and DFM fields).
2. `design_pipeline.h/.c` — orchestrate catalogue and KiCad asset resolution, topology construction, optional R2 netlist verification, companion checks, component/model bindings, and the engineering loop.
3. `topology.c` and `engineering_loop.c` — construct the supported circuit graph and resolve its component bindings.
4. `mna.c/.h` — solve the DC operating point, with AC and transient solvers available as separate MNA entrypoints.
5. `design_state.h/.c` — persist candidate/committed snapshots, artifacts, evidence, checkpoints, and append-only events tied to revisions.

The existing design pipeline already provided most of the required engineering infrastructure. The key R3 gap was not a missing generic AI layer: the previous R3 bridge stopped at a separate intent parser and did not adapt the intent into `CopperDesignIntent`, run the existing pipeline, or persist R3-specific validation results. The existing pipeline's built-in intent requirement evaluator was limited to the DC output-voltage requirement form.

## 2. R3 implementation added

### 2.1 Typed intake and validation

- `copper_r3.c/.h` parses the R3 envelope and its nested canonical `CopperDesignIntent`.
- Requirements and constraints use strict quantities, units, bounds, subject kinds, check families, and optional AC/transient analysis parameters.
- Numeric values are converted exactly into integer canonical units; conversions that cannot be represented exactly are rejected rather than silently rounded.
- Duplicate IDs, incompatible check/quantity pairs, invalid units, inconsistent bounds, unsupported fields, unsupported enum values, and non-English source-language markers are rejected.
- Assumptions always begin as proposed. Clarifications always begin unresolved. Model-produced JSON cannot claim trusted state transitions.

### 2.2 Pipeline adapter and evaluation

`copper_r3_pipeline.c/.h` connects an R3 intent to `copper_design_pipeline_run()`:

- It applies constraints to a private design-intent copy and clones the logical-net array before changing net classes.
- Mandatory conflicts with explicit net-class or DFM intent are rejected.
- Non-mandatory preferences may populate unspecified fields but cannot overwrite conflicting explicit values.
- The existing resolver/topology/netlist/model-binding/MNA path is run using caller-supplied `CopperDesignPipelineOptions`.
- Supported DC net voltage and resistor voltage/current/power/resistance checks are evaluated from the converged operating point.
- AC net voltage magnitude is evaluated from `mna_solve_ac()` at the specified frequency.
- Transient net-voltage minimum/maximum is evaluated from `mna_solve_transient()` over the requested time window.
- Catalogue requirements use the resolved component's `PartRecord` rating, compatible unit, requested rating bound, and verified source provenance. An unverified or incomplete source record cannot PASS.
- Unsupported measurement subjects and downstream check families remain UNVERIFIED; they are never coerced to PASS.

### 2.3 Trusted lifecycle and Design State

- `copper_r3_assumption_set_state()` records a Design State event before applying a one-way proposed → confirmed/rejected transition.
- `copper_r3_clarification_resolve()` records the resolution event before updating the in-memory clarification.
- Both operations require an active candidate revision.
- `copper_r3_replay_design_state_events()` reconstructs decisions after reparsing the original proposal and filters events by the selected committed/candidate snapshot revision.
- R3 results are recorded as evidence keys `r3.requirement.<id>` and `r3.constraint.<id>` when the ordinary `pipeline.intent` artifact exists on the candidate.

### 2.4 Prompt/schema/example

- `schemas/copper.r3-engineering-intent.v1.schema.json` defines the English-only payload contract and references the existing design-intent schema.
- `prompts/copper_natural_language_to_intent.md` defines the external English model's role and authority boundary. The model proposes; Copper validates.
- `examples/english_voltage_divider.r3.json` provides a complete test intent using a small resistor-divider board, DC requirements, a catalogue-rating check, a proposed assumption, and a two-layer constraint.

## 3. Implemented versus intentionally unverified

| Area | Current status | Reason |
|---|---|---|
| R3 parsing, typed requirements, canonical units | Implemented | Strict parser and schema validation |
| Adaptation into `CopperDesignIntent` | Implemented | Embedded design graph parsed by existing parser |
| Resolver/topology/circuit/DC MNA | Integrated | Calls existing deterministic design pipeline |
| DC requirements | Implemented | Uses converged node and resistor measurements |
| AC/transient requirement paths | Implemented in adapter | Uses existing MNA AC/transient entrypoints; no standalone end-to-end AC/transient fixture was executed in this acceptance run |
| Catalogue ratings | Implemented conservatively | Requires matching bound/unit and verified source provenance |
| Assumption/clarification lifecycle | Implemented | Trusted append-only event operations and revision-aware replay |
| Design State evidence | Implemented | R3 evidence attached to the candidate when pipeline intent artifact is available |
| Net class / layer count / track width / clearance constraints | Intent adaptation implemented | Physical board enforcement remains downstream; result is UNVERIFIED |
| Current/voltage limits | Supported when compatible DC measurement exists | Other subjects/analysis modes remain UNVERIFIED |
| PCB geometry, keepouts, placement groups, thermal | UNVERIFIED | No complete physical-layout/thermal evaluator connected to R3 yet |
| BOM cost/supplier pricing | UNVERIFIED | No verified price aggregation and currency-normalization service |
| Natural-language inference | External caller contract only | No embedded LLM runtime or model benchmark in this overlay |
| Native MSVC/KiCad acceptance | Not run | Requires target Windows/KiCad environment |

## 4. Main integration and correctness safeguards

- R3 constraint application does not mutate the caller's parsed design graph.
- Model-generated JSON cannot self-confirm assumptions or self-resolve clarifications.
- A rejected required assumption blocks synthesis; an unconfirmed required assumption and unresolved blocking clarification also block synthesis.
- Candidate event replay excludes decisions newer than the selected committed revision.
- Catalogue checks do not treat AI-provided text or a merely present rating as proof; rating and part identity provenance must be verified.
- Unsupported physical requirements and constraints remain UNVERIFIED.
- Optional preferences do not override explicit design data.

## 5. Verification performed

- GCC 14.2 Debug build: successful; CTest **23/23 passed**.
- Clang 17 Debug build: successful; CTest **23/23 passed**.
- GCC AddressSanitizer + UndefinedBehaviorSanitizer build with leak detection: successful; CTest **23/23 passed**.
- JSON Schema Draft 2020-12 schema checks: both the R3 schema and referenced design-intent schema are valid; the English example has zero validation errors.
- R3 parser/pipeline tests include DC voltage/current measurement, source-provenance gating for catalogue ratings, physical-DFM UNVERIFIED boundary, readiness blocking, persistence across Design State close/reopen, revision-aware event replay, evidence recording, and optional constraint behavior.
- JSON Schema Draft 2020-12 validation: the English example passes against the R3 schema and the referenced design-intent schema.

Not performed in this environment: MSVC 2026 compilation, Windows-native execution, KiCad-native ERC/DRC differential, actual fabrication export acceptance, standalone end-to-end AC/transient fixture tests, or a live LLM benchmark.

## 6. R3 exit assessment

The former R3 bridge gap is closed at the deterministic backend/API level: R3 now parses an engineering intent, gates incomplete assumptions and clarifications, feeds the existing Copper design pipeline, evaluates the measurements it can genuinely obtain, and stores trusted lifecycle/evidence in Design State.

This does **not** mean Copper is fabrication-ready or that every physical constraint is verified. Physical layout/DFM/thermal/BOM validation and native Windows/KiCad acceptance remain downstream work. The next sensible task after applying this package is the English-only natural-language benchmark against the actual pipeline, followed by addressing any failures revealed by that benchmark.

## 2026-11-30 follow-up audit

No R3 implementation change is included in the current R0/R1/R2 correctness overlay. The deterministic parser, readiness gate, topology/design-pipeline adapter and evaluator code remain present. The key integration gap remains the typed adapter from resolved R3 intent/topology to the current compiler-v1 native KiCad design-intent schema. Standalone AC/transient end-to-end fixtures and a real external English-model prompt benchmark also remain open. See `R0_R4_REMAINING_AUDIT_AFTER_PATCH.md` for the updated R3 checklist.
