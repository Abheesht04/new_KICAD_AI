# Copper deterministic electrical-search and topology hardening notes

Historical implementation notes for changes integrated into the Copper V2 source tree. This is documentation, not an overlay patch. These notes do not replace the current test registry in `BUG_REGISTRY.md`.

## Included changes

1. `electrical_search.h/.c` adds a deterministic MNA-backed candidate loop for a single resistor value in an otherwise fixed `Circuit`.
   - Each candidate is evaluated in an isolated scratch arena.
   - The source `Circuit` is never mutated.
   - Non-finite/non-positive candidate values are rejected individually.
   - Converged candidates are ranked by absolute target-node voltage error.
   - Feasibility is explicitly determined by the requested voltage tolerance.
   - The selected operating-point node voltages are retained in the caller's result arena.
2. `topology.c` validation now checks component terminal ranges, connection indices, terminal ownership, duplicate terminal assignments, terminal-to-connection consistency and per-net connection counts.
3. `engineering_loop.c` no longer silently maps an empty non-ground net to ground. It emits `NET_WITHOUT_CONNECTIONS` and refuses to build an electrically ambiguous circuit.
4. `EngineeringLoopResult` now reports `electrical_ready` independently from full `design_ready`. Physical/manufacturing incompleteness no longer hides a valid electrical result.
5. `engineering_loop_json.c` serializes `electrical_ready`.
6. `tests/test_optimization_loop.c` undefines `NDEBUG` before including `assert.h`, fixing Release builds where assertions were compiled out and test-only variables became unused under `-Werror`.
7. Added MNA candidate-loop and topology consistency regression tests.

## Build integration

`CMakeLists.txt` includes `electrical_search.c` in `copper_core` and registers `copper_electrical_search_tests`.

From the source directory:

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

## API usage

See `tests/test_electrical_search.c` for a complete working loaded-divider example. The core call is:

```c
CopperElectricalSearchSpec spec = {
    .variable_element_index = 2,
    .candidate_values_si = resistor_values_ohm,
    .candidate_count = resistor_value_count,
    .target_node = 2,
    .target_voltage_v = 3.0,
    .absolute_tolerance_v = 1e-3
};
CopperElectricalSearchOptions options = copper_electrical_search_default_options();
CopperElectricalSearchResult result;
CopperElectricalSearchStatus status = copper_electrical_search_run(
    &result_arena, &base_circuit, &spec, &options, &result);
```

`variable_element_index` must identify a resistor in the already validated circuit. Node 0 is ground and cannot be the target. Candidate values are SI ohms.

## Scope and limitations

This is a real, tested electrical candidate-evaluation loop, not yet a general circuit synthesizer or catalogue-driven optimizer. It optimizes one resistor in a fixed topology against one target-node DC voltage. It does not yet choose topology, select catalogue parts, optimize multiple values jointly, enforce component ratings inside the candidate loop, or emit a KiCad design-intent document. Those are the next integration steps.

The existing `CopperTopology` builder remains the canonical generated/imported connectivity graph. This patch hardens its validation but does not add a natural-language or recipe-based topology synthesizer.

## Historical verification note

The original note recorded 7/7 CTest tests for the smaller source snapshot at the time. The current integrated source now has 18 registered tests; see `AUDIT_REPORT.md` for Release, Debug and ASan/UBSan results on the current tree. Windows/MSVC and native KiCad CLI still require local verification.

## End-to-end loop covered by regression test

`tests/test_electrical_search.c` now builds a generated topology (5 V source + R1 + R2, with VIN/VOUT/GND nets), binds it through `engineering_loop_run()` to produce the MNA `Circuit`, and then runs the candidate search on R2. The deterministic candidate list includes 1.0 kΩ, 1.2 kΩ, 1.5 kΩ, 1.8 kΩ and 2.2 kΩ; with R1 = 1 kΩ and a 5 V source, the 1.5 kΩ candidate produces 3.0 V at VOUT and is selected.

This test proves the current C topology builder -> engineering component binding -> MNA -> deterministic candidate loop path. It is not yet the complete requirement-to-topology synthesis path or a catalogue-driven multi-variable optimizer.
