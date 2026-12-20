# Copper Design Intent Intake (v1)

> Historical module note: this document describes the initial intent parsing/resolution boundary. The subsequent `design_pipeline.c/.h` module now consumes the resolved records and builds topology, supported circuit bindings and DC MNA. See `DESIGN_PIPELINE.md` for the current adapter contract.

This patch adds the first deterministic boundary between an NLP/LLM-generated JSON design request and Copper's catalogue / KiCad asset resolution code. It intentionally stops before topology synthesis: the next brick is to build `CopperTopology` from the resolved records together, with explicit review of references, pins, nets and pin-to-pad mappings.

## Pipeline boundary

1. `json_extractor.c/.h` parses JSON into arena-backed tokens. Tokens retain byte spans into the original source; decoded strings are allocated only when requested. The parser rejects duplicate object keys, invalid JSON numbers, malformed Unicode escapes, invalid raw UTF-8 and nesting deeper than `COPPER_JSON_MAX_DEPTH`.
2. `design_intent.c/.h` validates `copper.design-intent` schema version 1 and copies the source into typed component, net, connection, requirement and DFM records.
3. `fab_rules_load()` loads the selected `.rules` data file and freshness-checks its source records. `copper_design_intent_apply_fab_rules()` fills missing fabrication-profile metadata and missing DFM limits from that data. Explicit DFM values from the intent are retained subject to manufacturer limits: an explicit minimum cannot relax a published minimum, and a maximum board thickness is tightened if the manufacturer limit is stricter. Preferences remain distinct from capability limits.
4. `intent_resolver.c/.h` resolves each component against existing `DesignCatalogueView` inputs, applies component rating constraints, optionally checks KiCad symbols / footprints / explicit pin-to-pad maps, then checks that every referenced net and pin exists.
5. The result is a resolved intent suitable for the next topology-construction step. No topology is mutated by these modules.

## DFM policy

When the JSON has no `dfm` member, Copper marks all profile values as assumed. The runtime must then load its configured default `.rules` profile and call `copper_design_intent_apply_fab_rules()` before treating those values as applicable. In this source snapshot, `jlcpcb_rules.rules` is the supplied default profile: `jlcpcb.rigid.fr4`, rigid FR-4, 2 copper layers, 1 oz outer copper, 1.6 mm nominal thickness, routed edge and green soldermask.

The `.rules` file now owns the profile defaults and the manufacturing limits. Manufacturing limits are not hardcoded in `design_intent.c`. The selected profile is checked against fabricator, board type, material, layer count, copper weight, edge type and soldermask class. A mismatched profile is rejected rather than silently applying JLCPCB capability values to another fabricator or material.

The rule loader has a freshness gate. The current `jlcpcb_rules.rules` data records source retrieval date `2026-11-19`; the tests load it using `today=2026-11-19` and a 30-day maximum age. Production should provide the actual current date and an appropriate freshness policy.

### Manufacturing limits versus routing preferences

- Rule limits are machine-readable requirements sourced per rule in `jlcpcb_rules.rules`.
- Routing preferences are initial optimizer choices, not manufacturing minima. The current profile uses 0.20 mm preferred track width / clearance and 0.60 mm via diameter / 0.30 mm via drill. These are conservative starting preferences for this prototype, and should be reviewed once current, net-specific current, thermal and impedance constraints enter the design-intent model.
- The NPTH pad-ring value is explicitly retained as a **recommendation**, because the JLCPCB capabilities table describes it as recommended rather than as a hard minimum.
- The 0.10 mm drill exception is conditional on board thickness and surface finish; the supplied standard profile uses the regular 0.15 mm drill capability. Copper does not silently select the conditional micro-drill option.

Source: JLCPCB's official rigid PCB capabilities table. It lists FR-4 materials and board options, 2-layer 1 oz trace/space capabilities, regular via/drill dimensions, annular-ring guidance, mask bridge, legend and routed-edge clearances. These values are manufacturer-specific and can change; do not interpret the profile as universal PCB design rules.

## API use

```c
Arena intent_arena;
Arena fab_arena;
CopperDesignIntent intent;
CopperDesignIntentError intent_error;
FabRuleSet fab_rules;

arena_init(&intent_arena, 64u * 1024u);
arena_init(&fab_arena, 32u * 1024u);

CopperDesignIntentStatus st = copper_design_intent_parse(
    &intent_arena, json_bytes, json_length, &intent, &intent_error);
if (st != COPPER_INTENT_OK) {
    /* Reject the intent and report intent_error. */
}

FabStatus fs = fab_rules_load(
    "jlcpcb_rules.rules", &fab_arena, current_date_iso, 30u, &fab_rules);
if (fs != FAB_OK) {
    /* Reject DFM readiness; stale/missing manufacturer data is not a pass. */
}

st = copper_design_intent_apply_fab_rules(&intent, &fab_rules, &intent_error);
if (st != COPPER_INTENT_OK) {
    /* Wrong profile, unsupported configuration, or incomplete rule set. */
}

/* Build DesignCatalogueView[] and optional KicadAssetRoots, then resolve. */
CopperIntentResolverOptions options = {0};
options.catalogues = catalogues;
options.catalogue_count = catalogue_count;
options.asset_roots = &asset_roots;
options.check_kicad_assets = true;
options.require_symbol = true;
options.require_footprint = true;
CopperIntentResolution resolution;
CopperIntentResolveStatus rs = copper_intent_resolve(
    &intent_arena, &intent, &options, &resolution);
```

All parser/resolver outputs live in their supplied arena. `CopperDesignIntent` strings are copied/decoded into `intent_arena`; raw token spans point into the caller-owned JSON source, which must remain valid during parsing only. Catalogue candidate pointers continue to refer to the catalogue memory passed to the resolver, so catalogue arenas must outlive the resolution object.

## Intent JSON notes

- `components` is required and non-empty.
- Each component has a unique `reference`.
- `value`, `requirements.target` and `requirements.tolerance` accept JSON strings or numbers.
- Component `rating_constraints` are expressed in the catalogue's integer engineering units and use the exact `PartRatingName`, `PartRatingBound` and `PartRatingUnit` identifiers.
- `nets`, `connections` and `requirements` are optional during early drafting, but an incomplete connection set cannot be treated as a complete electrical design.
- Each `(reference, pin)` pair may be connected only once. Connections are validated against the selected catalogue part's explicit symbol-pin map.
- Suggested KiCad assets and inferred pad mappings are not accepted as explicit mappings.
- Unknown fields are rejected by both the C parser and the JSON Schema contract at the top-level, component, rating, net, connection, requirement and DFM objects. Duplicate JSON keys are rejected by the tokenizer. The caller should still validate generated JSON against `schemas/copper.design-intent.v1.schema.json` as part of its front-end boundary.

## Current limitations

- No topology construction or concurrent mutation is included in this patch.
- No OpenMP is included yet. Establish the serial result as the reference before parallelizing independent extraction/resolution work.
- The current DFM profile covers a useful starter subset of the supplied fab rules. It is not a complete IPC rule engine, impedance stackup solver, current-capacity solver, thermal solver or manufacturing signoff flow.
- The DFM profile supports one fabricator ruleset per intent. It intentionally rejects mixed or mismatched per-rule provenance.
- LLM output is untrusted input. A valid JSON parse or a resolved part is not proof that the design is electrically safe or manufacturable.

## Test

The test `copper_intent_pipeline_tests` covers JSON syntax/Unicode/duplicate-key behaviour, typed intent extraction, absent and partial DFM intent, data-driven JLCPCB rule application, mismatch rejection, catalogue/rating resolution and explicit KiCad symbol/footprint/pin-pad mapping resolution.
