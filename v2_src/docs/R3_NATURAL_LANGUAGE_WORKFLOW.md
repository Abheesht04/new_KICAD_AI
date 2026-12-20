# Copper English Natural-Language Workflow

Copper accepts ordinary English engineering requests through an external language-model front end. Users should describe the outcome, function, interfaces, operating conditions, and meaningful constraints. They should not have to name KiCad symbols, footprints, pins, net names, component references, or the sequence of EDA operations.

The model proposes a complete candidate design graph and structured requirements. It does not certify that graph. Copper then applies exact parsing, catalogue resolution, topology validation, MNA, and the supported deterministic checks.

## Example request

“Build an unloaded 5 V to 3 V resistor-divider board using a 1 kΩ upper resistor and a 1.5 kΩ lower resistor. Keep the board to two layers.”

A candidate R3 JSON example is in `examples/english_voltage_divider.r3.json`. It includes a valid nested `copper.design-intent` graph, DC output and resistor-current requirements, a sourced catalogue-rating requirement, a proposed no-load assumption, and a two-layer constraint.

## Interaction policy

- Infer functional blocks and a candidate architecture from the whole English request.
- Ask only questions that block meaningful engineering progress or materially change safety, topology, feasibility, component qualification, or manufacturing.
- Keep user facts, proposed assumptions, and blocking clarifications separate.
- Never let generated JSON confirm an assumption or resolve a clarification. Trusted application actions persist those decisions in Design State.
- Run supported engineering stages without requiring the user to issue separate prompts for schematic, netlist, simulation, layout, and DFM.
- Display unsupported checks as UNVERIFIED, not PASS.
