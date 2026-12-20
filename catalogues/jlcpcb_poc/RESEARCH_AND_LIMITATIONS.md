# Copper JLCPCB proof-of-concept catalogue

Research snapshot: 2026-12-06. The records below are sourced from JLCPCB public component-detail pages. This is a sourcing/identity starter catalogue, not a claim of live stock, price, procurement eligibility, datasheet verification, or complete KiCad asset validation.

## Selected passive parts

| Copper ID | JLCPCB/LCSC ID | Manufacturer MPN | Package | JLCPCB-listed characteristics |
|---|---|---|---|---|
| `pipeline_resistor_1k` | C4182392 | Vishay Intertech CRCW06031K00FKECC | 0603 | 1 kOhm, ±1%, 100 mW, 75 V, thick film |
| `pipeline_resistor_1k5` | C471806 | YAGEO RC0603DR-071K5L | 0603 | 1.5 kOhm, ±0.5%, 100 mW, 75 V, thick film |

Primary public listing references:

- https://jlcpcb.com/partdetail/VishayIntertech-CRCW06031K00FKECC/C4182392
- https://jlcpcb.com/partdetail/YAGEO-RC0603DR071K5L/C471806

The JLCPCB pages identify the manufacturer, MPN, package and listed electrical characteristics. The catalogue deliberately does not embed stock or price: those values are volatile and must be fetched or re-observed at the time of BOM/quote generation. The JLC class is recorded as `extended` based on the listings.

## CAD assets and pin mapping

The `.sx` engineering catalogue uses KiCad's standard `Device:R` symbol and `Resistor_SMD:R_0603_1608Metric` footprint for both 0603 chip resistors. Pin 1->pad 1 and pin 2->pad 2 are represented explicitly. These are standard KiCad assets selected by package compatibility; the JLCPCB listing's EasyEDA library link is not a substitute for a checked KiCad symbol/footprint conversion. Run Copper's KiCad asset validation against the installed KiCad 9 libraries before treating these assets as verified.

## Connectors

The current 3-channel design's four connector positions are intentionally not represented as JLCPCB-sourced parts in this snapshot. Public JLCPCB results include custom SMT 2-pin assembly items, but the retrieved public records did not provide enough trustworthy detail to establish the exact pin-to-pad geometry and electrical orientation needed for this design. Keep the existing connector footprint only as a physical prototype placeholder and mark it unsourced/unverified. Do not include it in a JLC assembly BOM until the exact connector model and its EasyEDA/KiCad pad mapping have been inspected.

## API and data policy

JLCPCB's current API access page says Parts API access is application-based and subject to review/approval. The catalogue loader therefore supports an offline, provenance-bearing snapshot; it does not claim to call an authenticated official Parts API. Public product pages are used as the source of the snapshot. Refresh stock/price independently and retain an observation date whenever those fields are stored.

## Status

- Component identity source: captured, not independently manufacturer-datasheet verified.
- Electrical values: transcribed from JLCPCB product listings; marked `unverified` in Copper provenance until a human review checks manufacturer datasheets.
- KiCad symbol/footprint: standard-library selection, pending local asset validation.
- Stock/price: intentionally omitted.
- Connector sourcing: unresolved; not claimed as JLCPCB sourced.

## Integration with the existing three-channel project

The two Copper part IDs intentionally remain `pipeline_resistor_1k` and `pipeline_resistor_1k5`, matching the current design intent and existing pipeline fixture IDs. Add this catalogue as a higher-priority project catalogue in `.copper/build.json` while retaining the existing connector catalogue:

```json
{
  "priority": 300,
  "path": ".copper/catalogues/jlcpcb_poc/parts.sx",
  "name": "jlcpcb-poc",
  "source": "user"
}
```

Keep the existing catalogue entry that supplies `pipeline_input_connector` and `pipeline_output_connector`. The two resistor records here replace only the resistor identities. The companion `jlc_parts.sx` is loaded by the existing `jlc_catalogue_load()` API for LCSC ID and dated sourcing metadata; it is not a replacement for the engineering `parts.sx` catalogue.
