# Copper V2 CTest index

**Source snapshot:** `v2_src (4).zip` as audited on 2026-12-03, with the closeout overlay described in `AUDIT_REPORT.md`.

The exact CMake configuration used in the audit registers **33 always-on CTests**. The optional `copper_ngspice_divider_differential` is registered only when CMake finds ngspice; it was not registered in this environment because ngspice was unavailable.

| # | CTest target | Test source / driver | Primary coverage |
|---:|---|---|---|
| 1 | `copper_core_tests` | `tests/test_core.c` | Core parsers, integer geometry primitives, circuit and foundational APIs. |
| 2 | `copper_design_tests` | `tests/test_design.c` | Design model plus bidirectional schematic/netlist/PCB parity, including missing PCB pads and unmapped netlist nodes. |
| 3 | `copper_catalogue_asset_tests` | `tests/test_catalogue_assets.c` | KiCad symbol/footprint parsing; catalogue V1/V2; sourced pin metadata; inherited pins; unit/body-style mapping; duplicate symbols; one-to-one pin/pad identity. |
| 4 | `copper_topology_tests` | `tests/test_topology.c` | Logical topology, terminals, nets, connections, NC and pin electrical metadata propagation. |
| 5 | `copper_engineering_tests` | `tests/test_engineering_loop.c` | Engineering loop, circuit bindings and MNA evidence. |
| 6 | `copper_optimization_tests` | `tests/test_optimization_loop.c` | Candidate evaluation, acceptance, canonical board SHA-256 evidence and stale-action invalidation when represented geometry changes. |
| 7 | `copper_electrical_search_tests` | `tests/test_electrical_search.c` | Deterministic electrical candidate search. |
| 8 | `copper_intent_pipeline_tests` | `tests/test_intent_pipeline.c` | Intent validation and catalogue/resolution pipeline. |
| 9 | `copper_r2_verification_tests` | `tests/test_r2_verification.c` | R2 catalogue/part provenance, external-source confirmation, pin electrical compatibility matrix, companion metadata/connectivity/rating and malformed-storage rejection. |
| 10 | `copper_spice_fs_tests` | `tests/test_spice_fs.c` | SPICE include-root containment: in-root acceptance, traversal and absolute-path rejection; symlink escape on non-Windows. |
| 11 | `copper_design_pipeline_tests` | `tests/test_design_pipeline.c` | Intent-to-topology/circuit/MNA integration, catalogue pin-spec propagation, mandatory R2 netlist-verifier gate and readiness blocking. |
| 12 | `copper_design_state_tests` | `tests/test_design_state.c` | Design State API, revisions, artifacts and dependencies. |
| 13 | `copper_pcb_physics_tests` | `tests/test_pcb_physics.c` | Integer track geometry and outward-rounded resistance intervals. |
| 14 | `copper_physics_cli_tests` | `tests/run_physics_cli.cmake` | Physics CLI, report output and Design State registration. |
| 15 | `copper_router_tests` | `tests/test_router.c` | Deterministic routing geometry, obstacle candidates and BVH boundaries. |
| 16 | `copper_dfm_tests` | `tests/test_dfm.c` | DFM rules, measurement failures, NOT_APPLICABLE coverage, imported-geometry UNVERIFIED handling and report precedence. |
| 17 | `copper_placer_tests` | `tests/test_placer.c` | Placement proposals, candidate bounds and courtyard handling. |
| 18 | `copper_board_geometry_tests` | `tests/test_board_geometry.c` | Board geometry, outward pad AABBs, trapezoid rect_delta, filled-zone polygons, custom-pad primitive parsing, arc reconstruction/intersections and unsupported-geometry fail-closed regressions. |
| 19 | `copper_design_state_integration_tests` | `tests/test_design_state_integration.c` | Project/artifact/checkpoint integration. |
| 20 | `copper_kicad_design_compiler_tests` | `tests/test_kicad_design_compiler.c` | Native C KiCad writers, parser read-back, deterministic output, post-generation manifest integrity and pre-manifest schematic/PCB corruption fault injection (test-only core). |
| 21 | `copper_pcb_network_tests` | `tests/test_pcb_network.c` | Physical copper branch extraction, track junction decomposition and conservative resistance intervals. |
| `copper_pcb_post_layout_tests` | `tests/test_pcb_post_layout.c` | Physical pad-to-copper mapping, two-layer SMD/PTH network construction, post-layout DC MNA, upper-bound copper loss, fail-closed missing plating parameters and JSON evidence. |
| `copper_connectivity_tests` | `tests/test_connectivity.c` | Per-net connectivity for supported pads/tracks/vias/arcs, filled-zone islands, custom-pad primitives, trapezoids, orphan copper, singleton policy and fail-closed unsupported cases. |
| 22 | `copper_native_kicad_generation_cli` | `tests/run_kicad_design_compile_cli.cmake` | Native C generation CLI, asset-context CLI and connectivity TXT/JSON smoke path. |
| 23 | `copper_r3_tests` | `tests/test_r3.c` | R3 intent parsing, validation, assumptions, clarifications and readiness gates. |
| 24 | `copper_r3_pipeline_tests` | `tests/test_r3_pipeline.c` | R3 design pipeline with DC, AC and transient requirements, including passing and failing evaluator cases and provenance verdict counts. |
| 25 | `copper_r3_kicad_adapter_tests` | `tests/test_r3_kicad_adapter.c` | R3-ready design through R2 part resolution/assets, topology/MNA, typed compiler-v1 projection and native generation/read-back. |
| 26 | `test_R4_01_02_03_04_reproducibility` | `tests/test_R4_reproducibility.cmake` | Canonical identity under input reordering, asset sensitivity, native model read-back, manifest hash/path reproducibility and generated UUID constraints. |
| 27 | `test_msvc_source_hygiene` | `tests/check_msvc_source_hygiene.cmake` | Static source guard for known MSVC portability/warning hazards; this is not a substitute for running MSVC. |
| 28 | `copper_cli_workflow_tests` | `tests/test_cli_workflow.cmake` | CLI command dispatch, project workflows, status/report/debug/check/explain behavior. |
| 29 | `copper_cli_portable_json_tests` | `tests/test_cli_portable_json.cmake` | Format-independent portable design JSON export and Python executable discovery. |
| 30 | `copper_cli_build_gate_tests` | `tests/test_cli_build_gate.cmake` | Build command readiness gates and expected blocking behavior. |
| 31 | `copper_cli_build_e2e_tests` | `tests/test_cli_build_e2e.cmake` | End-to-end configured CLI build, artifact generation and Design State report. |
| 32 | `copper_kicad_oracle_json_tests` | `tests/test_kicad_oracle_json.cmake` | KiCad 9 ERC/DRC report-array classification: findings, excluded violations, unconnected items, ignored checks, malformed and unknown schema values. |
| 33 | `copper_design_import_strict_parity_tests` | `tests/test_design_import_strict_parity.cmake` | CLI design import parity status and --strict-parity exit behavior, including a failing fixture. |

## External acceptance (not part of CTest)

`tests/run_R4_kicad_acceptance.cmake` runs against an installed KiCad 9.0.6 CLI and a generated project. It captures ERC/DRC JSON, classifies report arrays, exports a KiCad S-expression netlist, runs Copper design import with strict parity, and hashes the evidence files. This is deliberately a manual/external acceptance script, not an always-on CTest, because KiCad CLI is not a build dependency.

## Platform notes

- `copper_spice_fs_tests` is always registered; the symlink-escape case is compiled only on non-Windows platforms.
- `copper_kicad_design_compiler_tests` links to a separate `copper_core_testing` library with `COPPER_TESTING=1`; production `copper_core` and `copper.exe` do not contain the fault-injection hook.
- `test_msvc_source_hygiene` is a static check. It does not establish that the source builds with MSVC `/W4 /WX`; a real Windows build remains required.
- KiCad JSON parser tests use controlled fixtures. They do not replace running the external acceptance script against the user's KiCad 9.0.6 installation.
