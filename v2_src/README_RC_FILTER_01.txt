COPPER STUDIO — RC_FILTER_01 NATIVE PCB COMPILER DEMO
=====================================================

WHAT THIS DEMO CONTAINS
-----------------------
RC_Filter_01.kicad_sch                  Generated schematic
RC_Filter_01.kicad_pcb                  Native compiler output before routing
RC_Filter_01_routed_FCu.kicad_pcb       Router output (front copper only)
RC_Filter_01.kicad_pro                  KiCad project file
sym-lib-table / fp-lib-table            Project-local library tables
.copper/assets/                         Local symbol and footprint snapshots
.copper/intent.json                     Typed compiler input
.copper/manifest.json                   Native compiler output manifest
RC_Filter_01_connectivity.json          Native connectivity report
RC_Filter_01_board_preview.png          2D preview rendered from routed PCB geometry
RC_Filter_01.design-intent.json         Reproducible compiler input
run_rc_filter_demo.ps1                  Windows PowerShell reproduction script

DESIGN
------
Board: 50 x 30 mm, 2 copper layers
Components:
  R1  1 kOhm, 0603, series stage 1
  R2  1 kOhm, 0603, series stage 2
  R3  1 kOhm, 0603, output load
  C1  1 nF, 0603, first shunt capacitor
  C2  1 nF, 0603, second shunt capacitor
  J1  1x02 generic pin header, external 5 V input / GND
  J2  1x02 generic pin header, VOUT / GND

Topology:
  J1.1 VIN -> R1.1
  R1.2 N1 -> R2.1
  N1 -> C1.1; C1.2 -> GND
  R2.2 VOUT -> R3.1 and C2.1 and J2.1
  R3.2 -> GND; C2.2 -> GND; J1.2/J2.2 -> GND

RESULTS IN THE LOCAL NATIVE TEST RUN
------------------------------------
Native C compiler:
  7 components, 14 pads, 4 nets, 0 no-connects
  Two-layer board outline generated
  Routing generated: no (compiler correctly keeps compile and route separate)

Copper route command (front copper only):
  F.Cu, 0.25 mm trace width, 0.20 mm clearance, 0.50 mm edge clearance
  1127 track segments added, 0 vias
  All 4 nets connected

Structural check:
  PASS: board structural validation

Connectivity:
  PASS: 4 / 4 nets; 0 failures; 0 unverified

IMPORTANT LIMITATIONS
---------------------
1. This is a direct native compiler demonstration using a manually reviewed
   copper.design-intent file. It does not demonstrate the complete natural-
   language -> approved R3 -> build workflow. The current workbench ask command
   still only emits a requirement draft in the user's Windows run.
2. The output-load interpretation is explicit here: the third 1 kOhm resistor
   is R3 across VOUT and GND. J1/J2 are generic physical boundary connectors.
3. The 5 V source is represented as an external test-source connector label.
   No executable voltage-source model is attached in this PCB-only demo.
4. The generic KiCad symbol and footprint identities remain UNVERIFIED for
   manufacturer/orderable identity. No MPN, manufacturer or ratings are claimed.
5. Symbol pin to footprint pad number correspondence is the standard-number
   mapping and remains unverified evidence; it is not manufacturer confirmation.
6. The 0.25/0.20/0.50 mm routing constraints are test inputs, not a selected
   manufacturer's published design rules.
7. No KiCad ERC, KiCad DRC, fabrication-profile DFM, thermal analysis, or MNA
   simulation is claimed as passed. These must be run separately.
8. The routed result is a single-layer F.Cu route on a 2-layer board; it has no
   vias and does not use B.Cu.

OPEN IN KICAD
-------------
Open RC_Filter_01.kicad_pro in KiCad. The generated schematic is
RC_Filter_01.kicad_sch. To inspect the routed result, open
RC_Filter_01_routed_FCu.kicad_pcb in the same project directory.
The original RC_Filter_01.kicad_pcb is preserved as the unrouted compiler output.

REPRODUCE ON WINDOWS
--------------------
From PowerShell, run:

  .\run_rc_filter_demo.ps1 `
    -CopperExe "D:\path\to\v2_src\build\Release\copper.exe" `
    -ProjectDir "D:\path\to\MyBoards\RC_Filter_01" `
    -SymbolsRoot "C:\Program Files\KiCad\9.0\share\kicad\symbols" `
    -FootprintsRoot "C:\Program Files\KiCad\9.0\share\kicad\footprints"

The script creates a timestamped native_preview_YYYYMMDD_HHMMSS folder, so it
will not overwrite an earlier generated project.
