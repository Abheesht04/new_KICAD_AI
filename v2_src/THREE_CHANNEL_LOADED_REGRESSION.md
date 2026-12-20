# Three-channel loaded-divider regression and local debugger root-cause fix

## Root cause from the 6 December 2026 local debugger report

The source overlay was present, the configured catalogue contained all four
requested part IDs, the R3 intent contained 13 components / 5 nets / 26
connections, and CMake was pointing at the intended `v2_src` tree. The remaining
resolution failure was caused by the actual Manus wrapper's J1 component:

- It supplied the exact `part_id` `pipeline_input_connector`.
- It also supplied a human-readable `description` added by the PowerShell
  wrapper: `Passive 2-pin external 5V DC input connector; ideal source model
  used for simulation.`
- It did not repeat `model_id` on the intent component; that model ID exists on
  the selected catalogue record.

`intent_resolver.c` had treated `description` as a strict catalogue text-search
filter even when an exact `part_id` was already provided. The complete J1
sentence did not occur in the catalogue description, so J1 was not resolved.
The pipeline correctly stopped before topology and bindings, leaving
`nets=0 bindings=0`. The CLI then incorrectly continued through its accepted
`PARTIAL` status and attempted R4 generation, leaving an output directory that
blocked a retry at the same revision.

## Fixes

1. `intent_resolver.c`: an exact `part_id` now takes precedence over descriptive
   metadata. Explicit `search_text` remains an intentional search filter;
   legacy `description`-based discovery is retained only when `part_id` is not
   supplied. Catalogue `model_id` fallback remains in place for J1.
2. `copper_cli_workflows.c`: the build command now fails closed when resolution,
   topology or binding completion is missing. It prints the component-level
   design-pipeline report and returns before creating an R4 output directory.
3. `tests/fixtures/design_pipeline/three_channel_loaded.r3.json` and
   `tests/test_design_pipeline.c`: the regression now matches the logged
   Manus wrapper exactly—J1 has the long custom description and no component
   `model_id`—while selecting the model from the catalogue.

## Regression and verification

The regression uses the exact user-supplied `parts.sx` catalogue (byte-for-byte
copy at `tests/fixtures/design_pipeline/three_channel_parts.sx`). It confirms:

- R3 parses with 13 components, 5 nets and 26 connections.
- All parts, logical pins, connections and topology resolve.
- J1 obtains the configured ideal 5 V source model from its catalogue record.
- J2-J4 remain physical-only connectors and do not become MNA elements.
- MNA constructs 10 electrical elements and converges.
- VOUT_A, VOUT_B and VOUT_C each measure approximately 2.142857142857143 V.

Verification in the Linux GCC 14.2 / CMake Release environment:

- Full C17 build: PASS.
- CTest: 45/45 PASS.
- Full `copper build` CLI exercise using the three-channel fixture, uploaded
  catalogue and local KiCad test asset roots: exit 0.
- CLI reports MNA CONVERGED with 13 components, 5 nets and 13 bindings.
- R4 candidate schematic and PCB generated; `copper debug all` confirms
  resolution, topology, circuit, MNA and schematic generation PASS.

## Release boundary

The R4 adapter remains intentionally PARTIAL. The supplied catalogue's
manufacturer, MPN and source references are placeholders (`Copper Pipeline
Test` and `example.invalid`), so component identity provenance remains
UNVERIFIED. The generated PCB has not been routed. External KiCad ERC/DRC,
physical connectivity, post-layout MNA, CAM export/read-back and manufacturing
qualification remain unperformed. This is not a fabrication-ready board.

The Windows/MSVC build and validation against the user's own KiCad 9 library
installation still require local acceptance.
