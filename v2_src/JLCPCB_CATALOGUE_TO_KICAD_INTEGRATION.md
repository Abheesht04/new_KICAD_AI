# JLCPCB catalogue identity through native KiCad generation

## Scope

This increment connects the existing offline JLCPCB/LCSC catalogue records to Copper's native schematic and PCB outputs. It does **not** claim authenticated live JLCPCB Parts API access, procurement availability, verified manufacturer datasheets, or a complete assembly BOM for the current connector set.

## Typed identity path

The exact LCSC orderable identifier is now carried through the following path:

1. `catalogues/jlcpcb_poc/parts.sx` stores `lcsc_id` on the selected `PartRecord`.
2. `part_catalogue.c` parses `lcsc_id`; `part_catalogue.h` exposes it as an optional typed field.
3. `copper_r3_kicad_adapter.c` includes it in the compiler-v1 component projection.
4. `kicad_design_compiler.c` parses it, incorporates it into the canonical design digest, and emits an instance-level `LCSC` property in both the schematic symbol and PCB footprint when the value is non-empty.
5. `board_kicad.c` reads the instance property back into `BoardFootprint.lcsc_id`.
6. `copper user parts-used` can join the board identity against the JLC catalogue by the exact LCSC ID, with Copper Part ID as a fallback.

Empty LCSC values are intentionally omitted from generated native files. They are not serialized as empty properties.

## Current proof-of-concept components

| Copper part ID | Manufacturer | MPN | LCSC ID | Package |
|---|---|---|---|---|
| `pipeline_resistor_1k` | Vishay Intertech | `CRCW06031K00FKECC` | `C4182392` | 0603 |
| `pipeline_resistor_1k5` | YAGEO | `RC0603DR-071K5L` | `C471806` | 0603 |

The component identity and electrical characteristics remain `UNVERIFIED` in Copper until a human checks manufacturer datasheets and the actual CAD/pad mapping. Connector identities in the three-channel fixture are still prototype placeholders and are **not** JLC-sourced.

## Project configuration

Copy `catalogues/jlcpcb_poc/parts.sx` and `catalogues/jlcpcb_poc/jlc_parts.sx` into the project workspace, retaining their relative paths. Register the engineering catalogue in `.copper/build.json` at a higher priority than the generic resistor catalogue. Keep the existing connector catalogue entry so J1-J4 still resolve:

```json
{
  "priority": 300,
  "path": ".copper/catalogues/jlcpcb_poc/parts.sx",
  "name": "jlcpcb-poc",
  "source": "user"
}
```

The companion `jlc_parts.sx` is a sourcing metadata snapshot, not an engineering-part catalogue. Load it with the existing `--jlc-catalogue` command option when producing the BOM/parts-used report.

Example from the Copper source root, after a native candidate has been generated:

```powershell
$project = "D:\Copper_UserRuns\MANUS_3CH_LoadedNetwork\three_channel_loaded"
$candidateRoot = Join-Path $project ".copper\derived\r4_candidates"
$candidateManifest = Get-ChildItem $candidateRoot -Filter "generation_manifest.json" -File -Recurse |
    Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
if (-not $candidateManifest) { throw "No R4 candidate found" }
$boardDir = $candidateManifest.Directory.FullName
$boardName = Split-Path -Leaf $boardDir
$board = Join-Path $boardDir "$boardName.kicad_pcb"

.\build-vs2026\Release\copper.exe user parts-used $board `
    --catalogue (Join-Path $project ".copper\catalogues\jlcpcb_poc\parts.sx") `
    --jlc-catalogue (Join-Path $project ".copper\catalogues\jlcpcb_poc\jlc_parts.sx") `
    --jlc-max-age-days 30
if ($LASTEXITCODE -ne 0) { throw "JLCPCB parts-used report failed" }
```

The maximum age is explicit because the JLC catalogue loader evaluates freshness against the current UTC date. This snapshot intentionally contains no stock or price observations. Refresh those values at quote time; do not infer current inventory from this file.

## Validation added

- `tests/test_core.c`: parses both engineering catalogue records and asserts the exact typed LCSC IDs.
- `tests/test_r3_kicad_adapter.c`: verifies LCSC metadata reaches native schematic and PCB instance properties and survives Copper PCB read-back for R1/R2.
- `kicad_design_compiler.c`: the LCSC ID participates in the canonical design digest; adding/changing the supplier identity changes the generated design identity.

## Live API boundary

The current implementation is deliberately snapshot-based. It does not authenticate to JLCPCB or promise real-time stock/price. JLCPCB Parts API access is application/review based. The current two LCSC IDs and MPNs are published catalogue records, but Copper keeps their verification state unverified pending datasheet and CAD review.
