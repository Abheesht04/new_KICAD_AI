# Copper + Manus API v2 R3 runner overlay

This overlay adds a Manus API v2 front-end for producing **candidate Copper R3 engineering intents**. Manus output is untrusted; Copper's native `design validate-intent` command remains the parser/readiness authority.

## Requirements

- Windows PowerShell 5.1 or PowerShell 7.
- Python 3.10 or later available as `py -3` or `python`.
- A built Copper executable in one of the runner's standard build locations, or pass `-CopperExe`.
- `MANUS_API_KEY` set in the PowerShell process environment. The key is never written into the repository, run folder, or output archive.
- Outbound HTTPS access to `https://api.manus.ai`.

## Single prompt-only experiment

From the Copper source root:

```powershell
$promptFile = ".\prompts\stress\005_loaded_two_stage_rc_filter.txt"
.\scripts\run_copper_manus.ps1 `
    -PromptFile $promptFile `
    -ManusProfile standard `
    -TimeoutMinutes 20
```

## Same experiment with catalogue context

The same request can be compared with catalogue evidence. For the RC filter test, use a CSV and its normalized Copper catalogue JSON if both are available:

```powershell
.\scripts\run_copper_manus.ps1 `
    -PromptFile $promptFile `
    -ContextFile @(".\_manual_rc_filter\rc_filter_parts.csv", ".\_manual_rc_filter\rc_filter_parts.context.json") `
    -ManusProfile standard `
    -TimeoutMinutes 20
```

Use a new run for each comparison; the default output path is timestamped. Compare `manus/intent_evidence.json`, `manus/proposal.r3.json`, `manus/native_validation.txt`, and `manus/review_notes.txt`.

## Batch prompt experiments

```powershell
.\tools\run_copper_manus_stress.ps1
```

The default batch includes a loaded RC filter, four-channel LED bank, MOSFET low-side load switch, and non-inverting op-amp. Each prompt is run independently and the harness writes `stress_summary.json` and `stress_summary.csv` under `deliveries/stress/`.

## Safety and stage boundaries

- Tasks are created with private visibility and connectors cleared.
- Structured output wraps the R3 JSON in a string because Manus Structured Output has a deliberately restricted JSON Schema subset.
- The adapter checks that the original request is preserved and rejects trusted assumption/clarification decisions.
- Copper native R3 validation runs before a project shell is created.
- A parse-valid `NEEDS_CLARIFICATION` or other non-READY intent is still a valid parsed proposal, not a build-ready design.
- The adapter creates a Copper project shell and stores the R3 intent when native parsing succeeds. It does **not** run `copper build`, MNA, AC/transient analysis, routing, KiCad ERC/DRC, CAM, or manufacturing validation.
- Before building, review the intent and configure `.copper/build.json` with catalogue sources, typed part pin maps, and supported electrical model templates. CSV scalar catalogue import alone does not automatically establish typed pin maps.

## Output layout

Each run contains:

- `input/`: exact prompt and copied context files.
- `manus/`: Manus create/detail/messages responses, structured result, raw and parsed R3, review notes, native validation, hashes, task/credit metadata, and errors.
- `projects/`: Copper project shell for native-parse-valid proposals.

The runner never stores `MANUS_API_KEY` in these output files.
