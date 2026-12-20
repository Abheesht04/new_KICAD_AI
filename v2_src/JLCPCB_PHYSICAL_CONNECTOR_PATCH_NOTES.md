# JLCPCB catalogue and physical-only connector patch

## Source basis

Based on the uploaded `Copper_Prototype_Connection_Pass(1).zip` (`v2_src/`)
source snapshot and the user's `parts.sx` catalogue supplied on 6 December 2026.
The uploaded catalogue is preserved byte-for-byte as a regression fixture.

## Changes

- Added `EngineeringComponentBinding.physical_only` and
  `EngineeringResolvedComponent.physical_only`.
- Unmodelled `PART_KIND_CONNECTOR` catalogue records remain physical topology
  and resolved components without being fabricated into MNA elements. The full
  connector pin inventory remains in the catalogue record; it is not
  constrained by the four-terminal MNA binding array.
- Explicit model templates are checked first, so J1's `dc_source_ideal` source
  still enters the MNA circuit. Unsupported non-connector kinds still require
  explicit model templates.
- Stress assessment skips physical-only connector hardware and resolves
  resistor currents by circuit-element reference rather than assuming topology
  component order equals MNA element order.
- Engineering JSON now reports `physical_only` for each resolved component.
- Added regression coverage for an interleaved physical connector and for the
  exact supplied four-part catalogue plus the logged 13/5/26 loaded-divider
  intent.
- Retained the JLCPCB resistor sourcing POC as a separate optional catalogue;
  it does not rewrite the user's uploaded placeholder MPNs or provenance.

## Verification

- GCC 14.2 strict Release build: PASS.
- CTest: 45/45 PASS.
- Supplied catalogue validation: PASS (four records, zero verified sources).
- Three-channel R3-to-MNA regression: PASS (13 components, five nets, 26
  connections; 10 electrical elements; all three outputs 2.1428571428571432 V).
- Full `copper build --project` CLI exercise with local fixture symbol/footprint
  roots: exit 0; MNA CONVERGED; 13 bindings; native KiCad schematic and PCB
  candidate generated; R4 adapter PARTIAL as expected for unverified identity
  and an unrouted preview board.
- `copper debug all`: intent, resolution, topology, circuit, MNA and schematic
  generation PASS.

Not performed: native Windows/MSVC build, validation against the user's own
KiCad 9 library tables, external KiCad ERC/DRC, routing, post-layout physics,
CAM export/read-back, or manufacturing qualification. The supplied catalogue
uses placeholder MPNs and `example.invalid` provenance; do not treat its part
identities as verified production parts.

See `THREE_CHANNEL_LOADED_REGRESSION.md` for the complete evidence and release
boundaries.
