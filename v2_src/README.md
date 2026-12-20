# R6 Cycle 4 build-config integration correction

## Root cause
The generated `.copper/build.json` contains `supplier_catalogues`, but the `parse_build_config()` implementation in the tested source did not allow that key in `root_keys`. Strict schema-v1 validation therefore stopped the command before it could report missing board dimensions.

The same source's end-to-end CLI test was still using the pre-offline-JLC fixture and did not configure a supplier catalogue. That is why its pass did not cover the failing default-template path or prove that supplier data was loaded by project builds.

## Included correction
This focused patch updates two files:

1. `copper_cli_workflows.c`: completes the Cycle 2 project-build supplier configuration path—root-key whitelist, optional JLC supplier catalogue loading (up to eight files), provider/path/age validation, adapter propagation and sourcing summary.
2. `tests/test_cli_build_e2e.cmake`: configures the engineering and offline supplier catalogues, then asserts exact supplier matching, unsourced reporting, JSON report validity and LCSC identity in the generated PCB.

It assumes the other Cycle 2 supplier types, parser, adapter and compiler changes are already integrated (the `JlcCatalogue` API and `CopperR3KicadAdapterOptions.jlc_catalogues` fields).

## Apply
From the `v2_src` source directory:

```powershell
git apply --check -p1 .\R6_CYCLE4_BUILD_CONFIG_FIX.patch
if ($LASTEXITCODE -ne 0) { throw "Build-config fix patch check failed" }
git apply -p1 .\R6_CYCLE4_BUILD_CONFIG_FIX.patch
if ($LASTEXITCODE -ne 0) { throw "Build-config fix patch failed" }
```

Patch paths are `a/copper_cli_workflows.c` and `a/tests/test_cli_build_e2e.cmake`, so use `-p1` from the `v2_src` directory.

## Verification performed
Starting from a fresh extraction of the supplied `v2_src (2)(8).zip`, applied the full Cycle 2, Cycle 3 and Cycle 4 patches, rebuilt with GCC 14.2 Release, and ran all 46 CTests: **46/46 passed**. Both `copper_cli_build_gate_tests` and the supplier-configured `copper_cli_build_e2e_tests` passed. This is not an MSVC verification; rerun the user's VS2026 build and CTest after applying.
