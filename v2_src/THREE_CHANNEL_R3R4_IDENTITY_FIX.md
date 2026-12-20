# Copper R3-to-R4 adapter identity fallback

## Why the three-channel build stopped

The Manus-generated embedded `copper.design-intent` contains the 13 components,
5 nets, 26 pin connections and three DC output requirements, but intentionally
omits the optional `design_id`, `name` and `description` presentation fields.

The R3 parser and deterministic engineering pipeline accept this valid shape.
The three-channel operating point therefore completes: 13 component bindings,
10 MNA electrical elements, and 2.142857 V at VOUT_A, VOUT_B and VOUT_C.

The typed R3-to-R4 adapter nevertheless required `pipeline.intent->design_id`
to be non-empty. Its project-name helper then only fell back to `design->name`.
With both optional fields absent, it rejected a valid, converged pipeline result
with a misleading topology/bindings/MNA error.

## Changes

- Removed the undocumented `design_id` requirement from the adapter's pipeline
  gate. The adapter still verifies that the pipeline's design exactly matches
  the parsed R3 design, that topology and bindings are complete, and that MNA
  converged.
- Split the former combined gate into specific diagnostics for missing parsed
  intent, source/design mismatch, incomplete topology, incomplete circuit
  bindings, and non-converged MNA.
- When both `design_id` and `name` are absent, generate the KiCad project folder
  name as `Copper_<first-16-hex-of-source-SHA256>`. This is deterministic for
  the exact source document. The original R3 JSON is persisted byte-for-byte;
  the fallback does not rewrite or invent identity fields in the source intent.
- Remove the newly created R4 staging directory if the adapter rejects the
  candidate before producing a valid native project. This prevents an empty
  directory from blocking a retry of the same candidate revision.
- Changed the adapter end-to-end regression to use the full Manus-shaped
  13-component, 5-net, 26-connection design with no embedded `design_id`,
  `name` or `description`. It exercises R3 pipeline, MNA, R4 native generation,
  source preservation and KiCad read-back.

## Verification

Performed in an isolated Linux GCC 14.2 / CMake build:

- Full C17 configure and build: PASS.
- CTest: 45/45 PASS.
- `copper_r3_kicad_adapter_tests`: PASS with the 13-component identity-free
  fixture. It verifies 13 generated schematic symbols, 13 board footprints,
  26 pads, 5 design nets (plus KiCad net 0), and a successful compiler read-back.
- The companion design-pipeline regression independently verifies 13 bindings,
  10 electrical elements, converged DC MNA and all three output requirements.

## Integration boundary

This is an incremental overlay for a source tree that already contains the
previous Manus resolver/physical-only connector fixes. Extract at the directory
containing `v2_src`, preserving the `v2_src/` paths.

Windows/MSVC Release and the user's installed KiCad 9 CLI acceptance are not
performed by this Linux verification. The initial PCB remains an unrouted
candidate, and this fix does not claim manufacturing readiness.
