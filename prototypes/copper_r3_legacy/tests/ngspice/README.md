# Optional ngspice differential fixture

`voltage_divider.cir` independently solves the same unloaded 5 V / 1 kΩ / 1.5 kΩ
divider used by `tests/test_design_pipeline.c`. It asserts VOUT = 3.0 V within
1e-9 V inside ngspice. CMake registers it as `copper_ngspice_divider_differential`
when `ngspice` is found or `-DCOPPER_NGSPICE_EXECUTABLE=...` is supplied.

This is a small independent solver cross-check, not a complete ngspice coverage
claim for every supported device, AC/transient analysis, model card or SPICE
subcircuit. Those require additional matched decks and tolerances.
