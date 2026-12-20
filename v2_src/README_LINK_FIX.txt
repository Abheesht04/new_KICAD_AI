Copper Studio E1/E2 MSVC link fix

Baseline: v2_src (9).zip supplied on 2026-12-20.

Root cause:
The implementations existed in the source tree but were omitted from
COPPER_CORE_SOURCES in CMakeLists.txt:
  - electrical_analysis.c
  - pcb_physics_si.c

The call sites and headers were present, so copper_core.lib contained
references to functions whose implementation object files were never linked.

Changes:
1. Add electrical_analysis.c to COPPER_CORE_SOURCES.
2. Add pcb_physics_si.c to COPPER_CORE_SOURCES.
3. Register tests/test_electrical_analysis.c as
   copper_electrical_analysis_tests in CTest.

The COPPER_CORE_SOURCES list is shared by copper_core and copper_core_testing,
so both production and test libraries receive the implementations.

Apply:
1. Extract this overlay into the v2_src root, replacing CMakeLists.txt.
2. Regenerate the existing build tree (important; CMake must regenerate the
   Visual Studio project files):
     cmake -S . -B build
3. Build:
     cmake --build build --config Release
4. Run focused tests:
     ctest --test-dir build -C Release -R "copper_electrical_analysis_tests|copper_pcb_physics_tests" --output-on-failure

This overlay does not include compiled binaries or generated Visual Studio
project files. Do not hand-edit copper.vcxproj or copper_core.vcxproj; let CMake
regenerate them from CMakeLists.txt.

Validation performed in the assistant environment:
- Clean CMake configure (GCC 14.2, Release): PASS
- copper_core and copper executable build: PASS
- copper_electrical_analysis_tests build and run: PASS
- copper_pcb_physics_tests build and run: PASS

Windows/MSVC validation remains to be performed on the user's machine.
