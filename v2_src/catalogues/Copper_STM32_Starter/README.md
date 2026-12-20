# Copper STM32 starter assets

This is a small additive starter bundle for the supplied Copper source baseline. It does not replace or modify Copper C source files.

## Files

- `catalogue/stm32g0b1cbt6.parts.sx` — Copper schema-v2 component record with 48 explicit GP LQFP48 pin-to-pad mappings and ST DS13560 Rev 6 source provenance. All manufacturer/rating sources remain `unverified` until the engineer reviews the datasheet and local CAD assets.
- `catalogue/stm32g0b1cbt6.jlc.sx` — separate JLCPCB sourcing row for LCSC C2847904. No stock or price is stored.
- `catalogue/stm32g0b1cbt6_pin_map.csv` — readable pin/pad map and candidate interface allocation.
- `engineering/STM32G0B1_DEV_BOARD_REV_A.md` — board architecture, constraints, unresolved decisions and release gates.

## Copper catalogue schema check

The `.parts.sx` file was parsed with the Copper CLI built from the user-supplied ZIP:

```text
PASS catalogue schema 2: 1 parts (0 with verified sources)
KiCad asset validation: NOT RUN (no symbol/footprint roots supplied).
A schema pass alone is not proof of KiCad asset or electrical-model compatibility.
```

The 0 verified-source count is intentional. Do not change the source status to `verified` until a human reviewer has checked the exact part and pinout.

## Validate against Windows KiCad 9 libraries

Copy `catalogue/` to `v2_src/catalogues/stm32_reference/`, then run from the directory containing `copper.exe`:

```powershell
.\copper.exe catalogue validate .\catalogues\stm32_reference\stm32g0b1cbt6.parts.sx `
  --symbols-root "C:\Program Files\KiCad\9.0\share\kicad\symbols" `
  --footprints-root "C:\Program Files\KiCad\9.0\share\kicad\footprints"
```

If KiCad is installed elsewhere, change only the two root paths. The expected next gate is exact symbol-pin and footprint-pad matching. Any missing base symbol or pad mismatch must be fixed before using the record in the design.

## Important

This is not a schematic or routed PCB. It is the verified-target candidate record and engineering definition needed before building the full design. The connector footprint, regulator BOM, passive identities and local KiCad library parity are still open.
