# Copper Workbench — Generic Passive Requirement & RC Topology Proposal

## Baseline

Prepared against the uploaded `v2_src (10).zip` source tree, with the previously integrated Workbench and KiCad catalogue extraction files retained.

## Files

- `workbench_passive.c` / `workbench_passive.h`: new modular passive-requirement extractor and review-only RC topology proposal builder.
- `workbench_intake.c`: integrates passive extraction into `workbench ask` and adds kΩ / k ohm / kΩ unit recognition to the SI mention scanner.
- `CMakeLists.txt`: registers `workbench_passive.c` in the Copper executable.
- `tests/test_workbench_cli.cmake`: adds a regression case for the two-stage loaded RC request.

## Behavior

For a request such as:

> Design a two-stage passive RC low-pass filter. Use three 1k ohm resistors and two 1nF capacitors, all in 0603 packages. Use a 5V input test source, common ground and a 1k ohm output load. Target a two-layer PCB measuring 50mm by 30mm.

The Workbench now extracts:

- R requirement: count 3, 1 kΩ represented as 1,000,000,000 µΩ, package 0603.
- C requirement: count 2, 1 nF represented as 1,000 pF, package 0603.
- An explicit output-load role hint for one resistor when the output-load value matches the resistor-group value.
- Unique generic CAD candidates when the exact symbol identity and package-sized metric footprint match the local catalogue. The catalogue record IDs, footprints and existing mapping-status evidence are retained. No manufacturer identities or ratings are invented.

When the prompt explicitly describes a two-stage low-pass, exactly three resistors, exactly two capacitors, and a matching output-load value, an additional `topology_candidate` is written to the request draft:

- R1: VIN to N1
- R2: N1 to VOUT
- C1: N1 to GND
- C2: VOUT to GND
- R3: VOUT to GND (output load)
- 5 V ideal source: VIN to GND, explicitly simulation-only
- Logical input/output terminals are included, but physical connectors remain `not_selected`.

## Evidence and safety boundary

- Component values are instance requirements; they are not written into generic KiCad catalogue identities.
- A catalogue candidate remains `proposal_only`.
- Pin-number correspondence remains `number-match-unverified`; no mapping is promoted to verified.
- If a unique local CAD candidate is unavailable, the candidate part/footprint remains `UNRESOLVED`.
- The topology graph is an intermediate Workbench proposal, **not** a canonical R3 intent. It requires user review and does not bypass R3 readiness, model binding, connector selection, fabrication-profile selection, or the existing build gate.
- The current parser materializes one requirement group per passive type (R and C) in a request. Multi-value groups, inductors, additional network patterns and broader natural-language grammar remain future work.

## Apply

Extract this overlay into the existing `v2_src` root, preserving relative paths. Then run:

```powershell
cmake -S . -B .\build -DCMAKE_BUILD_TYPE=Release
cmake --build .\build --config Release --target copper --parallel
```

The existing catalogue generated in the user's project can be reused. Rerun the same `workbench ask` command; the Workbench writes a new numbered request file and does not overwrite the prior draft. Inspect the newest request:

```powershell
Get-ChildItem "$project\.copper\workbench\requests" -Filter 'request-*.sx' |
  Sort-Object LastWriteTime -Descending |
  Select-Object -First 1 -ExpandProperty FullName
```

## Validation performed

- CMake Debug build: passed with strict GCC warnings enabled.
- Workbench CLI integration test: passed, including the new RC requirement and topology-candidate assertions.
- CTest: 58/58 passed, excluding `copper_general_multilayer_scaling` because that stress test exceeded the available run window.
- Python unit tests: 77 passed, 2 skipped.
- The fixture catalogue contains the resistor identity but not a capacitor identity; therefore the fixture regression checks C value/count extraction and leaves the C CAD candidate unresolved. The user's actual KiCad 9 scan did show `Device:C` with `Capacitor_SMD:C_0603_1608Metric`; the user run should resolve it from their project-local catalogue.
- No Windows/MSVC build was available in this session. The added module uses standard C17 library functions and is registered under the existing `/W4 /WX` policy, but the user's MSVC rebuild remains the final platform confirmation.
