# Incremental fix for the 6 December three-channel Manus build

Apply this overlay **on top of** the previously applied
`Copper_ThreeChannel_LoadedNetwork_Fix_Overlay.zip`.

Extract the ZIP into the directory containing `v2_src`, for example:

`D:\\cJSON-master\\Copper_Prototype_Connection_Pass`

Do not extract it inside `v2_src`, or Windows will create `v2_src\\v2_src`.

## Files replaced

- `v2_src/intent_resolver.c`
- `v2_src/copper_cli_workflows.c`
- `v2_src/tests/test_design_pipeline.c`
- `v2_src/tests/fixtures/design_pipeline/three_channel_loaded.r3.json`
- `v2_src/THREE_CHANNEL_LOADED_REGRESSION.md`

## Why this is the missing fix

The local report showed the old connector fix was present and the catalogue was
correct. The actual J1 `description` added by the Manus wrapper was mistakenly
used as an extra text search filter despite an exact `part_id`. J1 consequently
failed catalogue resolution, and the pipeline returned PARTIAL before building
any topology or bindings. This patch fixes that resolver behavior and makes the
CLI print detailed resolution diagnostics and stop before R4 output on any
incomplete topology/binding result.

The test fixture now reproduces the same J1 description and intentionally omits
`model_id` from the J1 intent component. The source model is selected through
the catalogue's `model_id` field, as in the user's project.

## Build configuration note

The local project report also showed `.copper/build.json` configured to use
`.copper/intents/design.r3.json`, while the actual Manus file is
`.copper/intents/design.manus_r3.json`. The command with an explicit R3 path
overrides that setting, but a plain `copper build --project ...` uses the config.
Update `r3_intent` in the project `build.json` to
`.copper/intents/design.manus_r3.json` before running without an override.

## Verification performed

- Fresh C17 Release build with GCC 14.2: PASS.
- CTest: 45/45 PASS.
- Full three-channel CLI build with the exact catalogue/intent fixture and local
  KiCad test asset roots: exit 0; 13 components, 5 nets, 13 bindings; MNA
  CONVERGED; three outputs at approximately 2.142857 V.
- `copper debug all`: resolution, topology, circuit, MNA and schematic
  generation PASS.

Windows/MSVC and the user's installed KiCad 9.0.6 libraries/CLI were not
executed in this environment. The R4 candidate is not a routing or fabrication
qualification.
