# Copper V2

Current R1–R4 closeout audit: [`AUDIT_REPORT.md`](AUDIT_REPORT.md).

Current bug/test evidence registry: [`BUG_REGISTRY.md`](BUG_REGISTRY.md).

Registered CTest inventory: [`tests/TEST_INDEX.md`](tests/TEST_INDEX.md).

Build: `cmake -S . -B build-vs2026 -DCMAKE_BUILD_TYPE=Debug` (or use the generator already configured for your Windows toolchain), then `cmake --build build-vs2026 --config Debug --parallel` and `ctest --test-dir build-vs2026 -C Debug --output-on-failure`.

The current implementation is tested on Linux with GCC, Clang and ASan/UBSan. Run the exact Windows/MSVC build and KiCad 9.0.6 acceptance script before treating the source as owner-accepted.
