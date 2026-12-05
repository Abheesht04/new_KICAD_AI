# Copper R3 — Engineering Intent, Readiness, and Evaluation

## Status

The R3 deterministic core is integrated with the existing Copper design pipeline. This closes the former R3 bridge gap: a parsed R3 envelope can now carry a valid `copper.design-intent` object, pass through the existing resolution/topology/circuit/MNA pipeline, evaluate supported requirements and constraints, and persist trusted decisions/evidence in Design State.

R3 language input is English-only. The prompt file is an interface contract for an external language-model caller; the C core does not embed or launch an LLM.

## Runtime path

`English request` → external intent extractor → R3 JSON → `copper_r3_parse()` → readiness gate → private design-intent overlay → `copper_design_pipeline_run()` → R3 evaluators → Design State evidence.

`CopperR3Intent.design` is a typed `CopperDesignIntent`, not a second design graph. The R3 runner copies the design structure and clones the net array before applying constraints, so R3 overlays do not mutate the caller's parsed design intent.

## Implemented evaluator coverage

| Check | Implemented behavior | Verdict boundary |
|---|---|---|
| DC MNA voltage | Named logical-net voltage from converged operating point | PASS/FAIL when measurable; otherwise UNVERIFIED |
| DC MNA component | Resistor voltage, branch current, power, and nominal resistance | PASS/FAIL when supported by the generated circuit; otherwise UNVERIFIED |
| AC MNA voltage | Named-net phasor magnitude at requested frequency | PASS/FAIL when AC MNA returns a valid phasor; otherwise UNVERIFIED |
| Transient MNA voltage | Min/max voltage across simulated waveform samples | PASS/FAIL when transient solver returns a valid waveform; otherwise UNVERIFIED |
| Catalogue rating | Component rating selected by quantity + explicit rating bound, with compatible unit and verified rating source | PASS/FAIL only when matching rating and rating-level source provenance are verified; otherwise UNVERIFIED |
| Net class | Applies the requested class to a copied logical net | UNVERIFIED after application because routing/physical behavior is not evaluated here |
| Layer count, track width, clearance | Attaches values to the design's DFM intent | UNVERIFIED until a physical PCB is generated and checked |
| Current/voltage limits | Measures compatible converged DC resistor/net values | PASS/FAIL when a matching DC measurement exists; otherwise UNVERIFIED |
| Geometry / DFM / BOM | Retains declarations and reports unsupported physical/pricing validation | UNVERIFIED |
| Temperature, placement groups, keepouts, fabrication profile | Retains declarations and reports missing downstream model/rule enforcement | UNVERIFIED |

A `FAIL` means the relevant deterministic measurement exists and violates the requested bounds. A missing measurement, unsupported subject, missing rating, or unverified source never turns into PASS.

## Trusted state lifecycle

Input JSON can propose assumptions only. It cannot claim an assumption is confirmed/rejected or a clarification is resolved. These are trusted application operations:

- `copper_r3_assumption_set_state()` permits a one-way transition from PROPOSED to CONFIRMED or REJECTED and appends a Design State event before updating the in-memory intent.
- `copper_r3_clarification_resolve()` persists the user/application resolution before marking the clarification resolved.
- `copper_r3_replay_design_state_events()` restores those decisions after reparsing the original proposal.

A candidate revision must be open before recording state decisions. Repeated or reverse transitions are rejected. Required unconfirmed assumptions, rejected required assumptions, and unresolved blocking clarifications each prevent pipeline execution with distinct readiness states.

## Constraint adaptation

- `net_class` updates only the named logical net and conflicts with an explicitly different net class.
- `layer_count`, `track_width`, and `clearance` update the corresponding DFM intent fields, with explicit-conflict detection.
- `current_limit` and `voltage_limit` are evaluated against supported converged DC measurements.
- Remaining physical constraints stay in the R3 intent and produce UNVERIFIED evidence until their downstream enforcement stages exist.

## Design State evidence

When the pipeline has an active candidate and its normal `pipeline.intent` artifact, each R3 requirement and constraint result is recorded under a stable `r3.requirement.<id>` or `r3.constraint.<id>` evidence key. PASS, FAIL, and UNVERIFIED remain distinct. Evidence is tied to the candidate revision.

## Scope boundaries

R3 does not implement natural-language inference itself, PCB placement/routing, geometry enforcement, thermal simulation, supplier price aggregation, or manufacturing release. Those require the external model caller or later Copper stages. The R3 API is an integration point, not an assertion that those capabilities already exist.

## Constraint semantics

`mandatory=true` (the default) means a contradiction with an explicit design value is a pipeline input conflict. `mandatory=false` means the constraint is a preference: it can populate an otherwise unspecified design value, but it cannot overwrite a different explicit value. Structural preferences still remain UNVERIFIED until physical layout/DFM execution confirms the resulting board.

## Build acceptance recorded for this source package

The final GCC 14.2 Debug build, Clang 17 Debug build, and GCC AddressSanitizer + UndefinedBehaviorSanitizer build with leak detection all completed with **23/23 CTest targets passing**. The R3 pipeline tests cover DC net/component evaluation, verified versus unverified catalogue ratings, DFM status boundaries, blocking readiness, state-event persistence/replay, candidate-versus-committed revision filtering, evidence recording, and optional-preference conflict behavior. Both JSON schemas passed Draft 2020-12 schema checks and the checked-in English example validated with zero errors. This result is not a substitute for MSVC 2026 or KiCad-native ERC/DRC acceptance; those were not run in this environment.
