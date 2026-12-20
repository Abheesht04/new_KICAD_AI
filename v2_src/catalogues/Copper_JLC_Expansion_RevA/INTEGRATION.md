# Integration

1. Copy the entire `catalogue` directory from this bundle into your project workspace, for example:

   `.copper/catalogues/jlcpcb_expanded/`

2. Keep the existing Copper engineering catalogue (`parts.sx`) configured exactly as it is. Do not replace it with `jlc_parts.sx`.

3. Point the existing `--jlc-catalogue` option at:

   `.copper/catalogues/jlcpcb_expanded/jlc_parts.sx`

4. Run a sourcing report against an existing board:

   ```powershell
   .\build-windows-verify\Debug\copper.exe user parts-used <board.kicad_pcb> `
     --catalogue <your-engineering-parts.sx> `
     --jlc-catalogue .\.copper\catalogues\jlcpcb_expanded\jlc_parts.sx `
     --jlc-max-age-days 30
   ```

5. For any component that is to be placed in a new design, create/review its engineering `PartRecord` separately. Confirm manufacturer datasheet, symbol pin electrical types, pin-to-pad mapping, exact footprint dimensions and orientation. Replace every `UNRESOLVED:` footprint marker before compilation.

6. Refresh stock, price, Basic/Extended class, assembly eligibility and orderable quantity from JLC at quote time. This bundle is not a live stock feed.

The source archive's existing `JLCPCB_CATALOGUE_TO_KICAD_INTEGRATION.md` describes the typed identity path and existing two engineering records. This overlay follows that same separation.
