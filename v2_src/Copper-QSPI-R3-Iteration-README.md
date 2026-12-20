# Copper QSPI R3 iteration package

This package addresses the issues visible in the R2 KiCad screenshots and the R2 schematic parser failure.

## Patch contents

`Copper-QSPI-Schematic-Layout-Fix.patch` targets the native C compiler source and its compiler regression tests:

- Emits KiCad schematic `no_connect` records as `(at x y)` with no unsupported angle argument.
- Replaces the current index-grid schematic symbol placement with a deterministic first-pass grouping heuristic: ICs centrally, connectors to the right, resistors to the left, capacitors below.
- Places instance Reference/Value fields outside the symbol's positive pin envelope rather than at the same fixed offset for every symbol.
- Right-justifies labels on pins on the left side of a symbol to reduce label/body collisions.
- Adds a dedicated no-connect fixture and regression test. The existing two-component reproducibility fixture is intentionally unchanged.

The schematic still uses local net labels attached directly to pin endpoints as its logical connectivity representation. This patch does not yet synthesize orthogonal wire segments between component pins. KiCad's netlist remains the authority for verifying logical net membership.

## R3 board placement

`Build-QSPI-NativePreview-R3.ps1` preserves the saved R3 intent and pin/pad map. It changes only the provisional compiler input board dimensions and coordinates:

- Board: 75 x 45 mm, 2 layers.
- J1 origin: `(7, 38)` mm, 90 degrees. This footprint's origin is pad 1, not its geometric centre; after rotation its long pin row extends along +X.
- U1: `(18, 24)` mm.
- R1: `(25, 22)` mm.
- C1: `(16, 30)` mm.
- C2: `(22, 30)` mm.
- J2: `(58, 28)` mm.

These are seed coordinates for a new candidate, not a proved legal placement. The KiCad DRC in the next step must confirm the geometry. No tracks or vias are added.

## Apply/build

Put the patch and `Apply-QSPI-Schematic-Fix.ps1` in the same folder. In PowerShell:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\Apply-QSPI-Schematic-Fix.ps1
```

The script checks patch applicability first, saves a timestamped backup, applies the patch, builds Release with the local VS2026 CMake build directory, and runs CTest. It stops before modifying anything if the patch does not apply cleanly.

## Generate and verify R3

After applying the patch and getting a successful MSVC build and CTest run:

```powershell
.\Build-QSPI-NativePreview-R3.ps1
.\Verify-QSPI-NativePreview-R3.ps1 -OpenInKiCad
```

The verification script runs ERC, exports the actual KiCad netlist, compares all 22 intended connected pins against the saved R3 intent, checks for 30 no-connect markers, and runs both PCB-only DRC and schematic-parity DRC. It writes CSV and text reports under the generated project's `oracle` directory.

## Validation of this patch package

The patch was applied to the source snapshot `v2_src (3)(4).zip`, configured and built in a Linux Release build, and its full CTest suite passed: **46/46**. This is not a substitute for the user's MSVC 2026 Release build and KiCad 9.0.6 oracle run; those remain the target-environment acceptance gates.

No generated board from this package should be treated as routed or manufacturing-ready.
