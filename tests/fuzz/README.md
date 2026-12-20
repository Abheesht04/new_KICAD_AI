# R5 parser fuzz targets

The fuzzers are opt-in and require a Clang distribution with libFuzzer support.
They are not part of the default Windows/MSVC or GCC builds.

From a Clang + Ninja environment:

```powershell
cmake -S . -B build-r5-fuzz -G Ninja `
  -DCMAKE_C_COMPILER=clang `
  -DCMAKE_BUILD_TYPE=Debug `
  -DCOPPER_NO_LIBM_CHECK=OFF `
  -DCOPPER_BUILD_FUZZERS=ON

cmake --build build-r5-fuzz --target copper_fuzz_ir copper_fuzz_spice copper_fuzz_json --parallel

.\build-r5-fuzz\copper_fuzz_ir.exe .\tests\fixtures\geometry -max_total_time=300 -max_len=262144
.\build-r5-fuzz\copper_fuzz_spice.exe .\tests\ngspice\r5_decks -max_total_time=300 -max_len=65536
.\build-r5-fuzz\copper_fuzz_json.exe .\tests\fixtures -max_total_time=300 -max_len=262144
```

libFuzzer writes crashing inputs and a recommended regression corpus to the
current working directory unless `-artifact_prefix` and `-jobs`/`-workers` are
configured. Preserve every crash as a regression test before fixing it.

The current targets fuzz three parser boundaries: KiCad-style S-expressions
(and the shared IR tree validator), SPICE deck text, and Copper's JSON token
parser. The board importer consumes the parsed IR; direct whole-board importer
fuzzing is not yet claimed by this target set.
