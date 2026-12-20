# Copper JLCPCB catalogue expansion — Rev A

This is an additive catalogue overlay for the Copper source tree. It does not modify Copper C sources, CMake files, routing code, or your passing baseline.

## Contents

- `catalogue/jlc_parts.sx` — 16 exact JLC/LCSC sourcing identities (14 new + the 2 existing resistor entries), with no stock or price claims.
- `catalogue/component_inventory.csv` — human-readable inventory, package/footprint hints and explicit unresolved states.
- `catalogue/existing_engineering_parts.sx` — unchanged copy of the existing two-part Copper engineering catalogue for reference only.
- `research/SOURCE_AND_VERIFICATION_NOTES.md` — source-backed component identity notes and what is not verified.
- `routing/ROUTER_CAPABILITY_REVIEW.md` — review of the router implementation in the supplied source archive.
- `INTEGRATION.md` — safe integration steps.

## Important data model distinction

Copper has two separate layers:

1. Engineering `parts.sx`: electrical component identity, symbol, footprint, ratings, pin maps and provenance. This is what a design resolver/compiler needs.
2. JLC `jlc_parts.sx`: LCSC orderable identity, MPN, JLC package, footprint/CPL metadata and source URL. This is sourcing metadata for BOM matching and assembly.

This overlay expands layer 2. It intentionally does **not** invent 14 electrical PartRecords or pin maps. The STM32 engineering record remains separately maintained and its symbol/footprint check already passed 1/1 in the user's KiCad 9 installation. The additional ICs are sourcing candidates until their symbol pin maps, electrical types, footprint pads and datasheets are reviewed.

Every new JLC identity in this snapshot is marked `extended` because the retrieved JLC product pages label those exact listings Extended. No Basic classification is inferred. No stock or price is embedded because those are time-sensitive and not needed for stable catalogue identity.

Some KiCad footprint IDs are deliberately `UNRESOLVED:...`. The loader requires a non-empty footprint string, but this string is a review marker, not a valid library reference. Do not generate a PCB with those parts until resolved.
