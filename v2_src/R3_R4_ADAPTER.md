# R3 → R4 typed KiCad adapter

Status: first in-memory vertical slice implemented; CLI orchestration and broad compiler-v1 expansion remain open.

## Purpose

`copper_r3_kicad_adapter.c/.h` projects an already parsed and READY `CopperR3Intent`, together with the result of `copper_r3_pipeline_run()`, into the restricted compiler-v1 model consumed by `kicad_design_compiler.c`.

The adapter does not resolve parts a second time, run MNA a second time, or write a second KiCad format. It uses the selected `PartRecord`, verified KiCad asset-resolution result, and explicit symbol-pin-to-footprint-pad map already produced by the R2/R3 pipeline. It then invokes the same native compiler implementation used by the existing compiler-v1 JSON/file frontends.

## Public entrypoints

- `copper_kicad_design_compile_json()` in `kicad_design_compiler.h` is an in-memory frontend. It invokes the same internal parser, schema validator, asset loader, native writer, canonical hashing and Copper parser read-back as `copper_kicad_design_compile()`.
- `copper_r3_kicad_adapter_compile()` in `copper_r3_kicad_adapter.h` validates the R3 and pipeline boundary, creates compiler-v1 JSON in memory, calls `copper_kicad_design_compile_json()`, and preserves source-R3 provenance in the generated project.

The existing `CopperKicadCompileOptions` layout is unchanged for source compatibility.

## Required preconditions

1. `copper_r3_readiness(intent) == COPPER_R3_READY`.
2. R3 pipeline has executed successfully, topology and bindings are complete, MNA converged, and no requirement/constraint verdict is FAIL.
3. The raw source R3 JSON is supplied and parses to the same R3 content as the provided typed intent. Trusted decision fields (assumption states, clarification resolutions and external-source confirmations) are intentionally restored from application state and are not trusted from the AI-authored source JSON.
4. The pipeline's resolved design must still match the original R3 design. Permitted R3 constraint overlays (for example a net-class value or DFM minima) are handled explicitly.
5. All components must have selected parts, resolved local KiCad symbols and footprints, and explicit valid pin mappings.

## Compiler-v1 compatibility boundary

The first bridge deliberately rejects designs it cannot represent without loss:

- Exactly two copper layers.
- Explicit board width and height (integer nanometres) within compiler-v1 bounds.
- Maximum 64 components.
- Single-unit, non-derived symbols in the currently supported compiler subset.
- Exact one-to-one symbol-pin / footprint-pad mapping.
- Every selected part pin must have exactly one net connection or exactly one explicit no-connect declaration.
- Every generated net must have at least two component terminals.
- Explicit and resolvable symbol/footprint library IDs.

An incompatible request is rejected before creating compiler output. The adapter does not invent no-connects, collapse multiple nets, silently drop unused net records, substitute a different footprint, or downgrade a multi-layer request.

## Candidate status and provenance

Successful native generation is not manufacturing approval. The compiler-v1 board is an initial, deterministic preview: it has no routed tracks or vias, and its initial placement has not been legalized against the full R7 constraints.

R3 requirements/constraints with UNVERIFIED results, unverified part identity, non-propagated net class/purpose/source metadata, assumptions, and fabrication rules not represented by compiler-v1 are emitted as explicit adapter findings. Such a project returns `COPPER_R3_KICAD_ADAPTER_PARTIAL` even when native generation and Copper parser read-back succeed.

The generated project retains:

- `.copper/r3_intent.json` — exact input R3 JSON bytes, with SHA-256 in the adapter report.
- `.copper/r3_adapter_report.json` — adapter status, R3 source hash, compiler intent/design hashes, projected counts and explicit warnings/gaps.
- The compiler's `.copper/intent.json` and `generation_manifest.json` — compiler-v1 projection and native-generation evidence.

If the source R3 JSON or adapter report cannot be written, the just-generated project directory is removed rather than leaving a provenance-incomplete candidate.

## Initial vertical-slice test

`tests/test_r3_kicad_adapter.c` runs `examples/english_voltage_divider.r3.json` through:

R3 parse/readiness → catalogue and asset resolution → R3 pipeline → topology and MNA → typed adapter → native schematic/PCB generation → Copper parser read-back.

It checks generated symbol/footprint/pad/net counts, preservation of the exact R3 JSON sidecar, rejection of a four-layer request, rejection of a tampered pipeline design, and rejection of raw source JSON that does not match the parsed typed R3 intent.

## Not yet implemented by this adapter

- No `copper user design build` CLI command yet. The current vertical slice is a C API because the present example needs an explicit circuit model-template binding that cannot be inferred safely from a part ID alone.
- No placement optimizer or router invocation. The generated PCB is intentionally unrouted and unlegalized.
- No automatic Design State stage/artifact registration in this first adapter increment. The next integration should register the R3 source, compiler projection, generated outputs and adapter report against a candidate revision.
- No universal semantic identity or manufacturing release manifest. The compiler's canonical identity remains scoped to compiler-v1.
- No multi-unit, derived-symbol, non-two-layer, multi-terminal routing or complete KiCad ERC/DRC support.

## Apply and build on Windows

From the project root, first check and apply the patch:

```powershell
 git apply --check .\Copper_R3_R4_Typed_Adapter.patch
 if ($LASTEXITCODE -ne 0) { throw "R3-to-R4 adapter patch does not match this source tree." }
 git apply .\Copper_R3_R4_Typed_Adapter.patch
 if ($LASTEXITCODE -ne 0) { throw "R3-to-R4 adapter patch failed." }
```

Then build the focused targets and run CTest:

```powershell
cmake --build build-vs2026 --config Debug --target copper copper_kicad_design_compiler_tests copper_r3_pipeline_tests copper_r3_kicad_adapter_tests
if ($LASTEXITCODE -ne 0) { throw "R3-to-R4 adapter build failed." }

ctest --test-dir build-vs2026 -C Debug -R "copper_kicad_design_compiler_tests|copper_r3_pipeline_tests|copper_r3_kicad_adapter_tests" --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "R3-to-R4 adapter tests failed." }

ctest --test-dir build-vs2026 -C Debug --output-on-failure
if ($LASTEXITCODE -ne 0) { throw "Copper CTest failed." }
```

For GCC / Clang in a fresh directory:

```sh
cmake -S . -B build-adapter -DCMAKE_BUILD_TYPE=Debug
cmake --build build-adapter --parallel
ctest --test-dir build-adapter -R "copper_r3_kicad_adapter_tests|copper_r3_pipeline_tests|copper_kicad_design_compiler_tests" --output-on-failure
```

Run the complete CTest suite as well. The known `copper_board_geometry_tests` stale expectation for the now-supported support-circle crossing is separate from this adapter test; update the expectation to `G2_OK` plus `intersects == true` when integrating the current geometry change.
