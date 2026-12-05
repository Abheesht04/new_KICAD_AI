# Product prototype scope

Copper should use Qwen/Manus (or another configured LLM) as the intent authoring front end. Do not build a new NLP stack inside Copper.

The LLM must produce a versioned R3 intent document. Copper owns validation, catalogue and footprint resolution, circuit simulation, CAD generation, routing, DFM, KiCad oracle execution, CAM read-back, and evidence. LLM output is always a candidate and must not bypass deterministic gates.

Near-term demonstrator target:

`prompt -> R3 intent JSON -> circuit/MNA -> KiCad schematic + PCB -> placement/routing -> KiCad Gerber/Excellon export -> Copper CAM parse/read-back -> Copper DFM + KiCad DRC -> revision-bound evidence bundle`

Each stage should emit an artifact and a typed status (`PASS`, `FAIL`, `UNVERIFIED`, `NOT_APPLICABLE`). A board can be generated when some DFM checks are unverified, but must be labelled `NOT_RELEASED_FOR_FABRICATION` until the required profile checks and external KiCad checks pass.

The current tree contains the individual foundations, not the entire orchestrated chain. The next engineering batch should add orchestration and missing DFM rules; geometry expansion can continue in parallel behind stable shared interfaces.
