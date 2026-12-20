# JLCPCB POC catalogue overlay

This folder contains two deliberately separate data layers:

- `parts.sx`: Copper engineering catalogue records (PartRecord identity, ratings, symbol/footprint and pin map).
- `jlc_parts.sx`: JLCPCB/LCSC sourcing metadata (LCSC ID, MPN, package, JLC class and source URL).
- `RESEARCH_AND_LIMITATIONS.md`: source evidence, integration notes and explicit limitations.

The two resistor records retain the existing IDs `pipeline_resistor_1k` and `pipeline_resistor_1k5`, so the existing three-channel intent does not need part-ID changes. Add `parts.sx` as a higher-priority catalogue entry in `.copper/build.json` and retain the existing connector catalogue. Do not treat `jlc_parts.sx` as an electrical catalogue; it is consumed by `jlc_catalogue_load()`.

All electrical and identity provenance records are intentionally marked `unverified` pending a human datasheet and CAD-asset review. No live stock or price is embedded.
