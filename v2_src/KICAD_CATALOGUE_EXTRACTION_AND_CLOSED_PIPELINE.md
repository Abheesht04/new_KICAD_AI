# Copper — KiCad catalogue extraction and closed engineering pipeline

## Purpose

This pass closes the missing evidence handoff between a user catalogue, installed
KiCad libraries, Manus R3 extraction, and Copper's existing deterministic
engineering pipeline. It does not weaken R3's requirement for a typed design
graph or relax missing/ambiguous asset checks.

## What Copper now extracts from KiCad

The native `copper assets map-catalogue` command reads exact symbol and footprint
IDs from a `copper.parts-json` or `.parts` catalogue using Copper's KiCad asset
parsers and resolver.

For each catalogue record it records:

- exact symbol and footprint IDs and the resolved local library file paths;
- effective symbol pin number, pin name, KiCad electrical pin type, unit and
  alternate body style;
- symbol reference prefix, default footprint, footprint filter and datasheet
  property;
- KiCad `Sim.*` symbol properties as raw evidence only (they are not assumed to
  be executable Copper MNA models);
- footprint pad number, pad type, shape, layer list, position, rotation, size,
  drill dimensions and drill offsets;
- whether the symbol-pin and footprint-pad number sets form an exact unique
  one-to-one match.

An automatic `PartPinMap` is proposed only when every effective symbol pin has
one unique number, every numbered footprint pad is unique, the sets are equal,
and neither asset ID was guessed from a generic suggestion. Multi-unit duplicate
pin numbers, extra/missing pads, missing assets and suggested IDs remain
unresolved.

### Evidence boundary

KiCad library files do not encode a universal symbol-pin-to-footprint-pad
relationship. Exact unique number equality is therefore a deterministic
inference, not manufacturer verification. Copper stores it as unverified
catalogue evidence and requires the user to acknowledge it explicitly at build
time with `--accept-inferred-kicad-maps`.

KiCad symbol electrical types (input/output/passive/power/etc.) are not
manufacturer operating or absolute-maximum ratings. No voltage/current limits,
MPNs, datasheet provenance or manufacturer identity are invented. Exact
manufacturer component identity must come from a user catalogue or another
trusted catalogue source.

## Native command

```powershell
copper assets map-catalogue parts.context.json `
  --symbols-root "C:\Program Files\KiCad\9.0\share\kicad\symbols" `
  --footprints-root "C:\Program Files\KiCad\9.0\share\kicad\footprints" `
  --out kicad_asset_evidence.json
```

The output is a machine-readable `copper.kicad-catalogue-evidence` report. It
contains full symbol and footprint metadata and proposed typed catalogue pin
maps/pin-role specifications where the conservative exact-number rule passes.

## User-facing Manus flow

`copper manus run` now:

1. imports each supplied CSV into `copper.parts-json`;
2. runs the native KiCad catalogue extractor against exact catalogue symbol and
   footprint IDs;
3. writes an enriched catalogue containing safe pin maps and KiCad-derived pin
   electrical-role specs;
4. writes a separate evidence report containing physical pad geometry and
   symbol metadata;
5. supplies the enriched catalogue, asset evidence, explicit model map (if
   supplied), and exact board-size context to Manus;
6. registers original source files for provenance and points `.copper/build.json`
   at the enriched catalogue and explicit model templates.

KiCad roots are auto-detected in common Windows KiCad 9/8/7, Linux and macOS
locations. They can be overridden with `--symbols-root` and
`--footprints-root`, or the paired environment variables
`COPPER_KICAD_SYMBOL_ROOT` and `COPPER_KICAD_FOOTPRINT_ROOT`.

Example:

```powershell
copper manus run `
  --project .\work\rc_filter `
  --prompt-file .\examples\rc_filter\prompt.txt `
  --source .\examples\rc_filter\parts.csv `
  --models-file .\examples\rc_filter\models.json `
  --board-size 50x30mm

copper manus inspect --project .\work\rc_filter
copper manus build --project .\work\rc_filter --accept-inferred-kicad-maps
```

`--models-file` uses the explicit `copper.model-maps` v1 schema. It is intended
for source fixtures and active-device models that cannot safely be inferred
from component kind. Passive R/C/L components use Copper's existing native
passive model path once their catalogue pins and component values are present.
Connectors remain physical-only unless an explicit model template is supplied.

## Build gate

A build still requires:

- native R3 readiness `READY`;
- a non-empty typed component, net and pin-to-net connection graph;
- complete KiCad symbol and footprint resolution for catalogue parts;
- no ambiguous or incomplete physical pin/pad mappings;
- explicit user acknowledgement for inferred exact-number pin/pad maps;
- explicit model templates for source fixtures and active devices that need them.

The acknowledgement does not convert inferred mapping evidence into verified
manufacturer data. It records that the user has reviewed and accepted the
number-matching convention for this build.

## Scope not inferred from KiCad

KiCad does not supply manufacturer ratings or arbitrary circuit semantics. The
following still require a catalogue, datasheet, user-supplied model map or a
supported simulation model source:

- voltage/current/power ratings and tolerances;
- manufacturer and orderable MPN identity;
- active-device MNA/SPICE model parameters and model pin order;
- board-level topology and net connectivity (Manus proposes this; Copper's
  native parser and engineering pipeline validate it).

The R3 design graph remains intentionally restrictive. A valid R3 parse is not
proof of electrical correctness. Copper's native build, MNA, KiCad readback,
ERC/DRC, routing and post-layout analyses remain separate acceptance stages.
