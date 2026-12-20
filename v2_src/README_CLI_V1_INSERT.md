## Project CLI workflow (V1)

Create a project using the filename the user wants Copper/KiCad to create. Run `new` from the parent directory; Copper creates a directory and the three matching KiCad files:

```sh
copper new power_stage.kicad_sch
cd power_stage
copper design "Create a 5 V voltage divider"
```

`copper design` preserves the natural-language request as a draft under `.copper/derived/`. It marks that request `needs_structuring`: this command does **not** invoke an LLM and does not silently fabricate an R3 intent. The structured R3 intent must be supplied at `.copper/intents/design.r3.json` (or another path selected in the build configuration).

Edit `.copper/build.json`, which `copper new` creates as an intentionally incomplete template. The schema-v1 example is `examples/copper.build.example.json`. Its important rules are:

- `board.width_nm` and `board.height_nm` are required positive integer nanometres. Example dimensions are illustrative only; Copper does not select board dimensions for the user.
- `catalogues` must explicitly name catalogue files and their source and display name. Paths are resolved relative to the project root unless absolute.
- `assets.symbol_root` and `assets.footprint_root` can explicitly point to local KiCad libraries. Project library-table discovery is used only where the tables are configured and resolvable.
- `models` supplies the electrical model kind and ordered symbol pin numbers for components that require model binding. `model_id` is an opaque catalogue key; Copper does not infer model kind, pin order, source polarity, or defaults from that identifier. Config-v1 supports resistor, capacitor, inductor, voltage-source and current-source templates. `use_intent_value` must be explicitly true. Unsupported active-device models are rejected until a richer model contract exists.
- `require_verified_identity` controls whether unverified catalogue identity blocks pipeline resolution; false does not convert unverified identity into verified data.

Build and inspect the persisted result:

```sh
copper build
copper status
copper debug pipeline
copper debug parts
copper debug topology
copper debug circuit
copper debug mna
copper debug board
copper debug connectivity
copper debug dfm
copper debug physics
copper explain intent.mna.scaled_residual
copper report
copper check path/to/board.kicad_pcb
```

`copper build` runs R3 readiness/replay, configured catalogue and KiCad asset resolution, the R3 engineering pipeline/MNA and the typed R3-to-R4 compiler adapter. It creates an **uncommitted candidate**. Compiler-v1 produces initial placement but does not legalize placement, route copper or insert vias. Internal Copper parser read-back is not external KiCad parity. The build therefore reports `PARTIAL` where appropriate and does not claim DRC, physical connectivity, manufacturing readiness or release.

`copper debug` reads the artifacts, stage records and evidence already stored in Design State; it does not recompute results. `copper explain` accepts a stored evidence key or artifact key. `copper check` runs board structural validation and a separate physical copper-connectivity analysis. Exit code 3 denotes connectivity FAIL, 4 denotes connectivity UNVERIFIED, and 2 denotes structural/input failure. It does not run KiCad ERC/DRC or rule-driven fabrication DFM; use the existing dedicated DFM and external KiCad commands for those gates.
