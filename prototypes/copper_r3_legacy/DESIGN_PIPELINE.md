# Copper Design Pipeline — Intent to MNA

Subsystem documentation for `design_pipeline.c/.h`, integrated into the Copper V2 C17 source tree. It describes the deterministic adapter between the design-intent parser, catalogue resolver, topology builder, engineering component bindings, DC MNA loop, and Design State numerical evidence API.

## Package contents

- `design_pipeline.h`, `design_pipeline.c`: public API and implementation.
- `tests/test_design_pipeline.c`: end-to-end and rejection regression tests.
- `tests/fixtures/design_pipeline/parts.sx`: synthetic catalogue for the divider.
- `tests/fixtures/design_pipeline/small_parts.sx`: small-capacitance mismatch fixture.
- `examples/voltage_divider_mna.intent.json`: unloaded 5 V to 3 V divider.

## Build integration

The root `CMakeLists.txt` already includes `design_pipeline.c` in `copper_core` and registers `tests/test_design_pipeline.c` as `copper_design_pipeline_tests`. No overlay patch or manual source-copy step is required. Build the complete source tree using the commands in the root `README.md`.

## What the adapter does

### Intent, resolution, and topology

The API accepts typed `CopperDesignIntent` or JSON. It calls the existing
`copper_intent_resolve()` and builds `CopperTopology` with resolved component
pin inventories, nets, connections, and no-connect declarations. The electrical
pass requires a valid logical pin inventory and valid connectivity. Footprint
pad mapping and KiCad asset verification are tracked separately; they are not
prerequisites for this pre-layout electrical simulation.

### Automatic passive bindings

Resolved resistor, capacitor, and inductor records become
`EngineeringComponentBinding` records. Values are parsed as SI engineering
notation, including `1k`, `1.5kOhm`, `4.7uF`, `100nF`, `10nH`, `5V`, and `250mA`.
Lowercase `m` means milli; uppercase `M` and `meg` mean mega. ASCII `u`/`U`
and the UTF-8 micro sign are supported.

When a nominal or typical catalogue value exists, the requested value is
compared with a relative tolerance of 1e-9. A mismatch rejects the binding
rather than silently selecting a contradictory part/value pair.

### Explicit models for sources and active devices

Non-passive parts require an explicit `CopperDesignPipelineModelTemplate`.
Copper does not invent a generic circuit model for a connector, IC, transistor,
or other unsupported part.

A model template can select by exact component reference, exact model ID, or
both. If the intent omits `model_id`, the adapter can use the resolved
catalogue record's `PartRecord.model_id`. If both selectors are supplied, both
must match. The template supplies a `CircuitElement`, an ordered symbol-pin
mapping for its `n1` through `n4` terminals, and optionally instructs the
adapter to parse the component's intent value. Pin numbers are verified
against the resolved symbol pin inventory, duplicates are rejected, and the
model pin strings are copied into the run arena.

In the sample divider, `J1` is an explicit **test-source boundary**. It maps
the connector's two logical pins to an ideal 5 V voltage source. This is a
testbench excitation, not a claim that a physical connector behaves as a
voltage source. A real design must supply an intentional source/testbench
abstraction or a suitable model for its actual supply device.

### MNA and requirements

The adapter calls the existing `engineering_loop_run()` and DC MNA solver.
It evaluates `dc_output_voltage` requirements against the corresponding intent
net. Supported units are `V`, `mV`, and `uV`. Unsupported requirement types
remain visible as UNVERIFIED and make the pipeline result PARTIAL.

The TXT formatter includes solver status, iterations, scaled residual, maximum
delta-V, gmin, node voltages, element currents, requirement target/tolerance/
actual/error, and pipeline diagnostics.

### Design State capture

When `options.design_state` is supplied, an active candidate must already
exist. The adapter registers artifacts for intent, resolution, topology,
circuit, and MNA; updates the associated pipeline checkpoints; and records
numeric evidence for solver diagnostics, mapped node voltages, and voltage
requirements. `intent_source_path` is optional; when supplied it is attached
to the intent artifact for the manager's normal file hashing.

## Status and limitations

`COPPER_DESIGN_PIPELINE_OK` means the **pre-layout electrical pipeline**
resolved the logical design, constructed the supported circuit, converged the
DC operating point, passed all supported DC voltage requirements, and met the
existing engineering loop's electrical-readiness criteria. It does not mean
the PCB design is generated, physically validated, DFM-clean, or manufacturable.

Current boundaries:

- DC operating point only; no AC or transient intent requirements.
- Only `dc_output_voltage` requirements are evaluated.
- Automatic bindings cover R/C/L passives. Other devices require explicit model
  templates with known terminal mappings.
- Active-device SOA and component-specific stress validation are not provided
  by this adapter.
- The existing catalogue resolver is used; this package does not add fuzzy
  MPN/name matching.
- No native `.kicad_sch`/`.kicad_pcb` writer, KiCad CLI invocation, PCB
  conductor extraction, post-layout MNA, DFM routing loop, Gerber, or Excellon
  generation is included.
- This is a C API and test target; it does not add a CLI subcommand.

## Regression coverage

The focused target verifies:

1. Unloaded 5 V divider from intent JSON through resolution, topology, passive
   bindings, explicit source template, circuit, DC MNA, and a 3.0 V requirement.
2. Rejection when an explicit passive value conflicts with the selected
   catalogue part's nominal/typical value.
3. Rejection when a non-passive part lacks an explicit model template.
4. Relative value-mismatch detection for small nF capacitances.
5. Rejection when a model template maps to a pin absent from the symbol.
6. Rejection when multiple model terminals map to the same symbol pin.
7. Catalogue `model_id` fallback when the intent omits `model_id`.
8. Model-template pin strings are copied into the run arena and remain valid
   independently of caller-owned stack strings.
9. Numeric MNA evidence and pipeline checkpoint registration in an active
   Design State candidate.

## Verification in the audited source snapshot

- GCC 14.2 strict Release build: passed; full CTest suite 18/18.
- GCC 14.2 Debug build: passed; full CTest suite 18/18.
- GCC AddressSanitizer + UndefinedBehaviorSanitizer build: passed; full CTest suite 18/18.
- GCC `-fanalyzer` on the adapter and other changed/high-risk modules: no diagnostics.
- The focused adapter tests remain registered as `copper_design_pipeline_tests`.

Windows/MSVC, native KiCad CLI validation and ngspice differential were not run in this environment. See root `AUDIT_REPORT.md`.
