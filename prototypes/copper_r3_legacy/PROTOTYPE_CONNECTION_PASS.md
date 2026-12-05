# Copper Prototype Connection Pass — 2026-12-05

Baseline: user-uploaded `v2_src (7).zip`.

## Changes in this pass

1. Added `g2_contact.c` to both production and test core source lists. The exact rational segment-contact kernel was already present in the source tree but was not compiled into Copper.
2. Added `gerber_macro_expr.c` to both core source lists. The fixed-point Gerber macro arithmetic evaluator was present but was not part of the build.
3. Added focused CTest targets for exact segment contact and Gerber macro expression evaluation.
4. Integrated the R5 completion overlay's `r5_drc.h`, `r5_differential.h/.c`, `r5_config.c`, and differential tests.
5. Added `r5_config.c` to the core source list and added its manifest serialization test. The test uses Copper's filesystem abstraction to satisfy MSVC source hygiene.
6. Added the shared geometry and CAM expression tests to the standard CTest run.

## Validation

- GCC C17 Release build: PASS.
- CTest: 45/45 PASS.
- Compiler policy: `-Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math`.
- This is a Linux/GCC build. Windows/MSVC and KiCad CLI execution have not been run in this environment.

## What this does not claim

- `g2_contact` supplies exact segment centreline contact and rational intersection primitives; it does not yet model every copper-boundary contact, pad contour, zone boolean, or complete branch splitting in R8.
- `gerber_macro_expr` evaluates fixed-point arithmetic expressions. It does not yet parse/expand all `%AM` macro primitives, aperture blocks, step-repeat, or compose ordered dark/clear images.
- DFM currently dispatches 15 of the 29 rule kinds in the fabrication rule set. The remaining rule kinds are not silently passed; they remain missing/unverified. Some dispatched checks also have explicit geometry coverage limits.
- Current CLI workflow has prompt capture and structured-intent build, board route, and DFM commands as separate steps. This pass does not claim a single prompt-to-routed-board-to-Gerber-to-DFM command has been implemented.
- Gerber parser is a reader/validator, not a Gerber exporter. Gerber generation/export remains an integration task, normally through KiCad CLI or a future native exporter.
- No board is certified for fabrication by this pass.

## Recommended next work

1. Implement a single `copper workflow` orchestration command around the existing structured R3 intent, build, placement, route, DFM, KiCad export, Gerber/Excellon read-back, and evidence capture.
2. Expand high-value DFM checks using typed board geometry, while keeping uncertain cases UNVERIFIED.
3. Extend CAM macro parsing and image composition, then compare exported fabrication layers with the source board.
4. Complete R8 track splitting and pad/via/zone connectivity after the shared geometry API is integrated.
