# Historical R2 closeout bundle notes (superseded)

This document describes an earlier focused R2 overlay and its original source baseline. It is retained for provenance only; it is not the current source integration procedure. The current deliverable is a complete source snapshot. Follow `README_INTEGRATION.md` and `AUDIT_REPORT.md` instead.

# Copper R2 closeout bundle

Source of truth: the user's latest `v2_src (3)(1).zip` archive.

This is a focused overlay containing the R2-affected source/header files, schemas, R2 regression tests, and the small fixtures needed by those tests. It is not a full Copper source distribution. Extract this archive over the existing project root and allow the listed files to overwrite their counterparts.

## Allocator compatibility audit

The project's allocator interface in `arena.h` is:

```c
void arena_init(Arena *a, size_t chunk_size);
void *arena_alloc(Arena *a, size_t size);
void *arena_alloc_array(Arena *a, size_t elem_size, size_t count);
void arena_destroy(Arena *a);
```

All R2 arena-array allocations use the project's actual argument order `(arena, element_size, count)`. The verifiers allocate their issue arrays from the caller-supplied arena; their storage has the same lifetime as that arena. The R2 tests initialise and destroy stack-owned arenas using the existing API.

## Validation performed on this bundle

- GCC C17 Debug build with the repository's strict warning policy (`-Wall -Wextra -Wpedantic -Werror`): passed.
- GCC Debug CTest: 21/21 passed.
- GCC AddressSanitizer + UndefinedBehaviorSanitizer build, leak detection enabled: 21/21 passed.
- Clang C17 Debug build with strict warnings: passed.
- Clang Debug CTest: 21/21 passed.
- All 10 JSON schemas pass Draft 2020-12 schema self-validation.
- `examples/voltage_divider_mna.intent.json` validates against the updated design-intent schema.

The R2 verification test target includes 21 table-driven pin-pair cases, explicit external-source tests, companion rating/connectivity/return-net/provenance cases, and catalogue completeness-provenance tests. A pipeline regression also verifies that the netlist and companion reports are emitted, MNA still runs for diagnostics, and unverified electrical metadata does not become a false PASS.

## Runtime behavior and limitations

1. `CopperDesignPipelineOptions.verify_netlist` is opt-in. Set it to `true` when invoking the pipeline to run R2.6. If KiCad asset extraction is disabled, the electrical pin types may be unavailable and the correct result is UNVERIFIED rather than PASS.
2. Companion verification runs after part resolution. Missing or unverified companion-completeness documentation is reported as UNVERIFIED. It is kept separate from pre-layout electrical readiness; the final fabrication/release verdict still needs to gate on companion completeness and physical placement.
3. A companion `max_distance_nm` rule is deliberately reported as placement-pending until the layout stage supplies actual pad coordinates. No distance claim is made from logical topology alone.
4. External source declarations in JSON must set `user_confirmed` to `false`. Only trusted application code should call `copper_design_intent_confirm_external_source()` after explicit user approval. This confirmation does not prove the external source's voltage/current adequacy; R3 requirements and constraints must do that.
5. The Copper pin-conflict matrix is a conservative initial rule set, not a claim of equivalence with KiCad ERC. The native KiCad 9.0.6 ERC differential remains outstanding.
6. Automatic insertion of missing companion components is intentionally not implemented.
7. MSVC 2026 was not available in this build environment. The Windows/MSVC build and CTest run remain required on the user's machine.

## R2 implementation scope

- R2.1–R2.5: catalogue pin metadata/provenance, effective inherited KiCad pin inventory, unit/body-style-aware resolver checks, and topology metadata preservation.
- R2.6: netlist electrical compatibility and driver checks.
- R2.7: explicit external-source declarations and trusted confirmation boundary.
- R2.8: datasheet-backed companion requirements and provenance for the completeness claim, including verified empty lists.
- R2.9: companion selection/rating/net-relation verification and explicit deferred placement checks.

R2 implementation is integrated in this bundle, but final acceptance still requires Windows/MSVC verification and native KiCad ERC comparison. Physical placement verification is completed with the R7 layout work rather than being falsely claimed here.

## 2026-11-30 follow-up: catalogue and mapping correctness

The later audit added duplicate top-level symbol-name rejection, one-to-one pin-map validation, and malformed companion connection-array rejection. See `BUG_REGISTRY.md` IDs `R2-KICAD-DUP-SYMBOL-01`, `R2-PINMAP-ONE2ONE-01` and `R2-COMPANION-ARRAY-01`, plus `R0_R4_REMAINING_AUDIT_AFTER_PATCH.md` for exact test evidence and remaining qualification work. The `Device:R` catalogue-resolution fixtures now match the KiCad 9.0.6 definition embedded in the owner-supplied production schematic. The library-level footprint is intentionally blank; only an explicit catalogue component record may choose a package.
