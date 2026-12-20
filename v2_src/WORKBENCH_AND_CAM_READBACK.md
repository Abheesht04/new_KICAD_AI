# Native engineering workbench and CAM readback

## What is now exposed

The previously dormant native workbench modules are compiled into the `copper`
executable and dispatched through `copper workbench`. The workflow checkpoints
each stage, fingerprints its configured inputs, hashes retained reports, and
requires a reset when inputs or evidence change.

Stages execute in this order:

1. R3 intent readiness.
2. Native Copper compile (only when `--compile yes` is configured).
3. KiCad ERC oracle.
4. Native board connectivity analysis.
5. KiCad DRC oracle.
6. Fabrication-profile DFM.
7. Limited straight-track resistance analysis.
8. DC operating point (when an OP deck is configured).
9. AC response (when an AC deck is configured).
10. KiCad CAM export and Copper Gerber/Excellon parser readback.

Missing optional inputs remain blocked or skipped according to their stage;
they are not converted into passes. The workbench prints
`Manufacturing readiness: NOT CERTIFIED` regardless of stage results.

## Existing KiCad board workflow

Open a Windows terminal in the Copper build directory and use the built
`copper.exe` (or `copper` on other platforms):

```powershell
copper workbench initialize "D:\Projects\MyBoard" `
  --symbols "C:\Program Files\KiCad\9.0\share\kicad\symbols" `
  --footprints "C:\Program Files\KiCad\9.0\share\kicad\footprints"

copper workbench configure "D:\Projects\MyBoard" `
  --schematic "D:\Projects\MyBoard\MyBoard.kicad_sch" `
  --board "D:\Projects\MyBoard\MyBoard.kicad_pcb" `
  --rules "D:\Projects\MyBoard\fab_rules.json" `
  --thickness-nm 35000 `
  --kicad-cli "C:\Program Files\KiCad\9.0\bin\kicad-cli.exe"

copper workbench run "D:\Projects\MyBoard"
copper workbench dashboard "D:\Projects\MyBoard"
```

`--rules` should point to a Copper fabrication-rule profile compatible with the
existing `fab_rules` schema. Add `--temperature-mc` to override the default
20,000 milli-degrees C used by the limited track-resistance analysis. To run
only one stage at a time use `step` instead of `run`. An absent R3 intent is
recorded as skipped; an absent compile configuration likewise does not invoke
the compiler. ERC still needs the matching schematic, and DRC needs the board.

The workbench stores its checkpoint and reports below:

```text
<Project>/.copper/workbench/plan.sx
<Project>/.copper/workbench/run/
```

After applying this workbench update, changing a configured input, or when a
stage leaves a partial CAM export, use `copper workbench reset <Project>`
first. The checkpoint schema was advanced so an older in-progress run cannot
be mistaken for a run that includes CAM evidence. Reset archives the previous run;
it does not modify the native schematic or board.

## CAM export/readback details

The final stage invokes KiCad CLI directly (no shell command construction):

```text
kicad-cli pcb export gerbers --output <run>/cam/gerbers --no-protel-ext --precision 6 <board>
kicad-cli pcb export drill --output <run>/cam/drill --format excellon --drill-origin absolute --excellon-units mm --excellon-zeros-format decimal <board>
```

KiCad documents `pcb export gerbers` as the one-layer-per-file Gerber export
intended for fabrication, and the singular `pcb export gerber` command is
deprecated in KiCad 9.0. The drill export accepts Excellon format and explicit
origin/unit/zero-format settings. See the official [KiCad 9.0 CLI documentation](https://docs.kicad.org/9.0/en/cli/cli.html).

Copper then enumerates `.gbr` and `.drl`/`.xln` outputs, parses each with its
native Gerber or Excellon parser, and stores file hashes and parser metrics in:

```text
<Project>/.copper/workbench/run/cam.json
<Project>/.copper/workbench/run/cam.sha256
<Project>/.copper/workbench/run/cam/gerbers/
<Project>/.copper/workbench/run/cam/drill/
```

The report binds the source board and KiCad CLI executable by SHA-256. It
records Gerber object/aperture/issue/unsupported counts and Excellon tool/hit/
error/warning counts for each file. Parser syntax errors and failed export
commands fail the CAM stage. Unsupported or partial formats remain unverified.

## Important boundary

CAM export and parsing are not CAM geometry verification. Copper does not yet
perform a complete Gerber dark/clear Boolean composition or compare exported
copper, mask, paste, silk, outline, and drill geometry against the typed KiCad
board. It also does not yet prove one-to-one drill correspondence with every
board pad and via. Therefore even a syntactically complete report is explicitly
`UNVERIFIED`, and this stage cannot certify manufacturing readiness.

The next R6/R9 increment should implement typed CAM geometry composition and
board-to-CAM parity, beginning with a narrow supported format subset and
explicitly reporting unsupported constructs. It should not relabel parser
success as geometric parity.
