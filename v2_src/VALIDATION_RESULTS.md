# Validation results — Copper R1–R4 closeout source

Date: 2026-12-03  
Source: user-uploaded `v2_src (4).zip` plus the targeted full-file closeout overlay.  
Environment: Linux x86-64, GCC 14.2.0, Clang 17.0, CMake, strict C17.

## Verified in this environment

| Build/test | Result |
|---|---:|
| GCC Debug build and CTest | **33/33 passed** |
| Clang Debug build and CTest | **33/33 passed** |
| GCC ASan + UBSan with leak detection build and CTest | **33/33 passed** |
| KiCad ERC/DRC JSON classifier fixture tests | Passed as part of CTest |
| Strict parity CLI mismatch test | Passed; strict mode returns exit code 3 |
| Pre-manifest schematic and PCB read-back fault injection | Both rejected; generation manifest not published |
| Post-generation manifest tamper detection | Passed |
| Updated engineering-design JSON Schema checks | All three schema files validated |
| Test-hook isolation | `COPPER_TESTING` symbol exists only in `copper_core_testing`, not production `copper_core` |

The 33 always-on tests are listed in [`tests/TEST_INDEX.md`](tests/TEST_INDEX.md). The optional `copper_ngspice_divider_differential` test is only registered when ngspice is found.

## Not run / owner-side acceptance required

| Validation | Status |
|---|---|
| Exact Windows/MSVC 2026 `/W4 /WX /fp:strict` build and CTest | Not run in this environment |
| Native KiCad 9.0.6 ERC/DRC/netlist/parity acceptance | Not run in this environment; `kicad-cli` unavailable |
| ngspice differential | Not run; ngspice unavailable |
| Windows/Linux deterministic-output comparison | Not run |

`test_msvc_source_hygiene` is a static guard and is not a substitute for a real MSVC build. The KiCad JSON classifier tests use controlled fixtures; the external acceptance script must still be run with real KiCad 9.0.6 reports.

## Interpretation

The 33/33 results establish that the registered code/test suite passes on the tested Linux compilers and under the tested sanitizers. They do not establish full KiCad ERC equivalence, arbitrary-geometry completeness, full zone refill, a fabrication-ready board, or Windows acceptance. See [`AUDIT_REPORT.md`](AUDIT_REPORT.md) for the bounded R1–R4 closeout and remaining engineering limitations.
