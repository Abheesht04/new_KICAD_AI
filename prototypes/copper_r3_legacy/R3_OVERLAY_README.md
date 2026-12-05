# Historical R3 overlay instructions (superseded)

This document describes an earlier incremental R3 overlay and is retained only as project history. It is not the integration procedure for the current full source snapshot. Use `README_INTEGRATION.md` and `WINDOWS_INTEGRATION_STEPS.txt` for current steps.

---

# Copper R3 — Complete deterministic intent integration overlay

This overlay completes the R3 backend integration on top of the R2 closeout source tree. Apply it **after** `Copper_R2_Closeout_Files.zip` has been applied to the base `v2_src (3)(1).zip` tree.

R3 is English-only. It does not add multilingual processing, translation, or an embedded LLM runtime.

## What this overlay adds

- Strict English-only R3 JSON parsing, typed requirements, exact canonical-unit normalization, duplicate-ID checks, and readiness gates.
- An embedded `CopperDesignIntent` and adapter into the existing resolver → topology → netlist verification → component binding → circuit construction → DC MNA pipeline.
- Deterministic R3 evaluators for supported DC measurements, AC net-voltage magnitude, transient net-voltage range, and sourced catalogue ratings.
- Explicit `PASS`, `FAIL`, and `UNVERIFIED` results. Unsupported physical, thermal, price, and manufacturing checks remain `UNVERIFIED`.
- Constraint application with conflict detection. Mandatory constraints cannot overwrite contradictory explicit intent; optional preferences cannot overwrite explicit values.
- Trusted assumption confirmation/rejection and clarification resolution through append-only Design State events, with revision-aware replay.
- R3 requirement/constraint evidence stored against the Design State candidate revision.
- Focused parser, pipeline, provenance, state-replay, and preference tests.

## Apply

1. Extract the base source archive.
2. Extract `Copper_R2_Closeout_Files.zip` into the source root.
3. Extract this R3 overlay into the same source root, allowing files to be replaced.

The ZIP contains repository-relative paths at its root; do not extract it into a nested folder.

## Build and test

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug --parallel
ctest --test-dir build -C Debug --output-on-failure
```

## Important scope boundary

The R3 backend is integrated with the deterministic design pipeline. The natural-language prompt is a contract for an external English-capable model caller; this overlay does not embed, launch, or benchmark a language model. Layout generation, physical geometry enforcement, thermal analysis, supplier-price aggregation, and fabrication sign-off are downstream capabilities and are not asserted as complete. Those checks remain visibly `UNVERIFIED` until their corresponding engines and evidence exist.
