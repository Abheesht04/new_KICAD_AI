cmake_minimum_required(VERSION 3.20)
project(CopperStudio VERSION 2.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(COPPER_SANITIZE "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(COPPER_TRACE "Enable trace diagnostics" OFF)
option(COPPER_NO_LIBM_CHECK "Lint geometry modules for floating point and libm" ON)

set(COPPER_CORE_SOURCES
  IR.c arena.c board.c board_kicad.c circuit.c copper_linalg.c
  schematic.c kicad_acceptance.c kicad_design_compiler.c project_kicad.c netlist_kicad.c design_parity.c connectivity.c board_object_ref.c json_extractor.c r5_kicad_drc.c r5_config.c r5_differential.c gerber.c gerber_macro_expr.c g2_contact.c pcb_network.c pcb_post_layout.c design_intent.c intent_resolver.c
  copper_design.c copper_design_json.c topology.c topology_json.c engineering_loop.c engineering_loop_json.c electrical_analysis.c electrical_search.c design_pipeline.c optimization_loop.c optimization_loop_json.c design_resolver.c
  kicad_asset_resolver.c kicad_catalogue_extract.c design_resolution_json.c
  copper_project.c design_state.c design_state_integration.c copper_spice.c copper_spice_expand.c copper_spice_fs.c
  cplx.c dfm_check.c excellon.c fab_rules.c filesystem.c g2_types.c
  jlc_catalogue.c kicad_assets.c kicad_library_table.c mna.c nmath.c pcb_physics.c pcb_physics_si.c route_sizing.c
  part_catalogue.c catalogue_json.c copper_r3.c copper_r3_pipeline.c copper_r3_kicad_adapter.c netlist_verify.c part_companion_verify.c placer.c report.c router.c route_search.c sexpr.c sha256.c u128.c
  copper_cli_workflows.c engineering_request.c csv_reader.c pin_review_csv.c
  pin_profile_bind.c circuit_synthesis.c circuit_commit.c
  circuit_intent_review.c)

add_library(copper_core STATIC ${COPPER_CORE_SOURCES})
target_include_directories(copper_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

function(copper_apply_compile_policy target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /fp:strict)
  else()
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -Werror -ffp-contract=off -fno-fast-math)
  endif()
  if(COPPER_SANITIZE AND NOT MSVC)
    target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    get_target_property(copper_target_type ${target} TYPE)
    if(copper_target_type STREQUAL "STATIC_LIBRARY")
      target_link_options(${target} INTERFACE -fsanitize=address,undefined)
    else()
      target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
  endif()
endfunction()

copper_apply_compile_policy(copper_core)
if(COPPER_TRACE)
  target_compile_definitions(copper_core PUBLIC COPPER_TRACE=1)
endif()
if(NOT MSVC)
  target_link_libraries(copper_core PUBLIC m)
endif()

add_executable(copper
  copper_cli.c
  workbench_cli.c workbench_analysis.c workbench_catalogue.c
  workbench_intake.c workbench_passive.c workbench_route.c workbench_cam.c)
target_link_libraries(copper PRIVATE copper_core)
target_compile_definitions(copper PRIVATE COPPER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper)

if(COPPER_NO_LIBM_CHECK)
  foreach(module board.c board_kicad.c dfm_check.c connectivity.c board_object_ref.c gerber.c pcb_network.c r5_differential.c placer.c router.c fab_rules.c jlc_catalogue.c pcb_physics.c)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${module}" module_source)
    if(module_source MATCHES "#[ \t]*include[ \t]*<math\\.h>" OR
       module_source MATCHES "(^|[^A-Za-z0-9_])(double|float)([^A-Za-z0-9_]|$)" OR
       module_source MATCHES "\\b(sin|cos|sqrt|hypot|fabs|floor|ceil|atan2|llround)\\s*\\(")
      message(FATAL_ERROR "Floating point/libm use is forbidden in ${module}")
    endif()
  endforeach()
endif()

enable_testing()

add_executable(copper_r5_config_manifest_tests tests/test_r5_config_manifest.c)
target_link_libraries(copper_r5_config_manifest_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_r5_config_manifest_tests)
add_test(NAME copper_r5_config_manifest_tests COMMAND copper_r5_config_manifest_tests "${CMAKE_CURRENT_BINARY_DIR}/r5_config_manifest_test.json")

add_executable(copper_g2_contact_tests tests/test_g2_contact.c)
target_link_libraries(copper_g2_contact_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_g2_contact_tests)
add_test(NAME copper_g2_contact_tests COMMAND copper_g2_contact_tests)

add_executable(copper_gerber_macro_expr_tests tests/test_gerber_macro_expr.c)
target_link_libraries(copper_gerber_macro_expr_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_gerber_macro_expr_tests)
add_test(NAME copper_gerber_macro_expr_tests COMMAND copper_gerber_macro_expr_tests)
add_executable(copper_core_tests tests/test_core.c)
target_link_libraries(copper_core_tests PRIVATE copper_core)
target_compile_definitions(copper_core_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_core_tests)
add_test(NAME copper_core_tests COMMAND copper_core_tests)

add_executable(copper_design_tests tests/test_design.c)
target_link_libraries(copper_design_tests PRIVATE copper_core)
target_compile_definitions(copper_design_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_design_tests)
add_test(NAME copper_design_tests COMMAND copper_design_tests)

add_executable(copper_catalogue_asset_tests tests/test_catalogue_assets.c)
target_link_libraries(copper_catalogue_asset_tests PRIVATE copper_core)
target_compile_definitions(copper_catalogue_asset_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_catalogue_asset_tests)
add_test(NAME copper_catalogue_asset_tests COMMAND copper_catalogue_asset_tests)

add_executable(copper_topology_tests tests/test_topology.c)
target_link_libraries(copper_topology_tests PRIVATE copper_core)
target_compile_definitions(copper_topology_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_topology_tests)
add_test(NAME copper_topology_tests COMMAND copper_topology_tests)

add_executable(copper_engineering_tests tests/test_engineering_loop.c)
target_link_libraries(copper_engineering_tests PRIVATE copper_core)
target_compile_definitions(copper_engineering_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_engineering_tests)
add_test(NAME copper_engineering_tests COMMAND copper_engineering_tests)

add_executable(copper_optimization_tests tests/test_optimization_loop.c)
target_link_libraries(copper_optimization_tests PRIVATE copper_core)
target_compile_definitions(copper_optimization_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_optimization_tests)
add_test(NAME copper_optimization_tests COMMAND copper_optimization_tests)

add_executable(copper_electrical_analysis_tests tests/test_electrical_analysis.c)
target_link_libraries(copper_electrical_analysis_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_electrical_analysis_tests)
add_test(NAME copper_electrical_analysis_tests COMMAND copper_electrical_analysis_tests)

add_executable(copper_electrical_search_tests tests/test_electrical_search.c)
target_link_libraries(copper_electrical_search_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_electrical_search_tests)
add_test(NAME copper_electrical_search_tests COMMAND copper_electrical_search_tests)

add_executable(copper_intent_pipeline_tests tests/test_intent_pipeline.c)
target_link_libraries(copper_intent_pipeline_tests PRIVATE copper_core)
target_compile_definitions(copper_intent_pipeline_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_intent_pipeline_tests)
add_test(NAME copper_intent_pipeline_tests COMMAND copper_intent_pipeline_tests)

add_executable(copper_r2_verification_tests tests/test_r2_verification.c)
target_link_libraries(copper_r2_verification_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_r2_verification_tests)
add_test(NAME copper_r2_verification_tests COMMAND copper_r2_verification_tests)

add_executable(copper_spice_fs_tests tests/test_spice_fs.c)
target_link_libraries(copper_spice_fs_tests PRIVATE copper_core)
target_compile_definitions(copper_spice_fs_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_spice_fs_tests)
add_test(NAME copper_spice_fs_tests COMMAND copper_spice_fs_tests)

add_executable(copper_circuit_synthesis_tests tests/test_circuit_synthesis.c)
target_link_libraries(copper_circuit_synthesis_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_circuit_synthesis_tests)
add_test(NAME copper_circuit_synthesis_tests COMMAND copper_circuit_synthesis_tests)

add_executable(copper_circuit_commit_tests tests/test_circuit_commit.c)
target_link_libraries(copper_circuit_commit_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_circuit_commit_tests)
add_test(NAME copper_circuit_commit_tests COMMAND copper_circuit_commit_tests)

add_executable(copper_circuit_intent_review_tests tests/test_circuit_intent_review.c)
target_link_libraries(copper_circuit_intent_review_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_circuit_intent_review_tests)
add_test(NAME copper_circuit_intent_review_tests COMMAND copper_circuit_intent_review_tests)

add_executable(copper_design_pipeline_tests tests/test_design_pipeline.c)
target_link_libraries(copper_design_pipeline_tests PRIVATE copper_core)
target_compile_definitions(copper_design_pipeline_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_design_pipeline_tests)
add_test(NAME copper_design_pipeline_tests COMMAND copper_design_pipeline_tests)

add_executable(copper_design_state_tests tests/test_design_state.c)
target_link_libraries(copper_design_state_tests PRIVATE copper_core)
target_compile_definitions(copper_design_state_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_design_state_tests)
add_test(NAME copper_design_state_tests COMMAND copper_design_state_tests)

add_executable(copper_pcb_physics_tests tests/test_pcb_physics.c)
target_link_libraries(copper_pcb_physics_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_pcb_physics_tests)
add_test(NAME copper_pcb_physics_tests COMMAND copper_pcb_physics_tests)

add_executable(copper_route_sizing_tests tests/test_route_sizing.c)
target_link_libraries(copper_route_sizing_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_route_sizing_tests)
add_test(NAME copper_route_sizing_tests COMMAND copper_route_sizing_tests)

add_test(NAME copper_physics_cli_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DCOPPER_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/physics_cli_test
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_physics_cli.cmake)

add_executable(copper_router_tests tests/test_router.c)
target_link_libraries(copper_router_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_router_tests)
add_test(NAME copper_router_tests COMMAND copper_router_tests)

add_executable(copper_dfm_tests tests/test_dfm.c)
target_link_libraries(copper_dfm_tests PRIVATE copper_core)
target_compile_definitions(copper_dfm_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_dfm_tests)
add_test(NAME copper_dfm_tests COMMAND copper_dfm_tests)

add_executable(copper_placer_tests tests/test_placer.c)
target_link_libraries(copper_placer_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_placer_tests)
add_test(NAME copper_placer_tests COMMAND copper_placer_tests)

add_test(NAME copper_placement_routing_cli_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DCOPPER_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/placement_routing_cli_test
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_placement_routing_cli.cmake)

add_executable(copper_board_geometry_tests tests/test_board_geometry.c)
target_link_libraries(copper_board_geometry_tests PRIVATE copper_core)
target_compile_definitions(copper_board_geometry_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_board_geometry_tests)
add_test(NAME copper_board_geometry_tests COMMAND copper_board_geometry_tests)

add_executable(copper_design_state_integration_tests tests/test_design_state_integration.c)
target_link_libraries(copper_design_state_integration_tests PRIVATE copper_core)
target_compile_definitions(copper_design_state_integration_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_design_state_integration_tests)
add_test(NAME copper_design_state_integration_tests COMMAND copper_design_state_integration_tests)

# Native C replacement for the former Python KiCad design compiler.
# A separate test-only core enables controlled read-back corruption tests.
# The production copper_core/copper executable never contains this hook.
add_library(copper_core_testing STATIC ${COPPER_CORE_SOURCES})
target_include_directories(copper_core_testing PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(copper_core_testing PRIVATE COPPER_TESTING=1)
copper_apply_compile_policy(copper_core_testing)
if(COPPER_TRACE)
  target_compile_definitions(copper_core_testing PUBLIC COPPER_TRACE=1)
endif()
if(NOT MSVC)
  target_link_libraries(copper_core_testing PUBLIC m)
endif()

add_executable(copper_kicad_design_compiler_tests tests/test_kicad_design_compiler.c)
target_link_libraries(copper_kicad_design_compiler_tests PRIVATE copper_core_testing)
target_compile_definitions(copper_kicad_design_compiler_tests PRIVATE
  COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" COPPER_TESTING=1)
copper_apply_compile_policy(copper_kicad_design_compiler_tests)
add_test(NAME copper_kicad_design_compiler_tests COMMAND copper_kicad_design_compiler_tests)

add_executable(copper_board_object_ref_tests tests/test_board_object_ref.c)
target_link_libraries(copper_board_object_ref_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_board_object_ref_tests)
add_test(NAME copper_board_object_ref_tests COMMAND copper_board_object_ref_tests)

add_executable(copper_r5_kicad_drc_tests tests/test_r5_kicad_drc.c)
target_link_libraries(copper_r5_kicad_drc_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_r5_kicad_drc_tests)
add_test(NAME copper_r5_kicad_drc_tests COMMAND copper_r5_kicad_drc_tests)

add_executable(copper_r5_differential_tests tests/test_r5_differential.c)
target_link_libraries(copper_r5_differential_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_r5_differential_tests)
add_test(NAME copper_r5_differential_tests COMMAND copper_r5_differential_tests)

add_executable(copper_gerber_tests tests/test_gerber.c)
target_link_libraries(copper_gerber_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_gerber_tests)
add_test(NAME copper_gerber_tests COMMAND copper_gerber_tests)

add_executable(copper_pcb_network_tests tests/test_pcb_network.c)
target_link_libraries(copper_pcb_network_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_pcb_network_tests)
add_test(NAME copper_pcb_network_tests COMMAND copper_pcb_network_tests)

add_executable(copper_pcb_post_layout_tests tests/test_pcb_post_layout.c)
target_link_libraries(copper_pcb_post_layout_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_pcb_post_layout_tests)
add_test(NAME copper_pcb_post_layout_tests COMMAND copper_pcb_post_layout_tests)

add_executable(copper_connectivity_tests tests/test_connectivity.c)
target_link_libraries(copper_connectivity_tests PRIVATE copper_core)
copper_apply_compile_policy(copper_connectivity_tests)
add_test(NAME copper_connectivity_tests COMMAND copper_connectivity_tests)

# Optional independent solver differential. Copper's native tests do not
# depend on ngspice; when installed, the divider deck verifies the same 3 V
# operating point through an external simulator.
set(COPPER_NGSPICE_EXECUTABLE "" CACHE FILEPATH "Path to ngspice executable")
if(NOT COPPER_NGSPICE_EXECUTABLE)
  find_program(COPPER_NGSPICE_EXECUTABLE_AUTO NAMES ngspice ngspice.exe)
  if(COPPER_NGSPICE_EXECUTABLE_AUTO)
    set(COPPER_NGSPICE_EXECUTABLE "${COPPER_NGSPICE_EXECUTABLE_AUTO}")
  endif()
endif()
if(COPPER_NGSPICE_EXECUTABLE)
  add_test(NAME copper_ngspice_divider_differential
    COMMAND ${CMAKE_COMMAND}
      -DNGSPICE_EXECUTABLE=${COPPER_NGSPICE_EXECUTABLE}
      -DNGSPICE_DECK=${CMAKE_CURRENT_SOURCE_DIR}/tests/ngspice/voltage_divider.cir
      -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/ngspice/run_divider.cmake)
endif()

# Native C generator, asset-context, and connectivity CLI smoke test.

add_test(NAME copper_native_kicad_generation_cli
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DCOPPER_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/native_kicad_compile_cli
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_kicad_design_compile_cli.cmake)

add_executable(copper_r3_tests tests/test_r3.c)
target_link_libraries(copper_r3_tests PRIVATE copper_core)
target_compile_definitions(copper_r3_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_r3_tests)
add_test(NAME copper_r3_tests COMMAND copper_r3_tests)

add_executable(copper_r3_pipeline_tests tests/test_r3_pipeline.c)
target_link_libraries(copper_r3_pipeline_tests PRIVATE copper_core)
target_compile_definitions(copper_r3_pipeline_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_r3_pipeline_tests)
add_test(NAME copper_r3_pipeline_tests COMMAND copper_r3_pipeline_tests)

add_executable(copper_r3_kicad_adapter_tests tests/test_r3_kicad_adapter.c)
target_link_libraries(copper_r3_kicad_adapter_tests PRIVATE copper_core)
target_compile_definitions(copper_r3_kicad_adapter_tests PRIVATE COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}" COPPER_TEST_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}")
copper_apply_compile_policy(copper_r3_kicad_adapter_tests)
add_test(NAME copper_r3_kicad_adapter_tests COMMAND copper_r3_kicad_adapter_tests)

add_test(NAME test_R4_01_02_03_04_reproducibility
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DCOPPER_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/r4_reproducibility
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_R4_reproducibility.cmake)

add_test(NAME test_msvc_source_hygiene
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_msvc_source_hygiene.cmake)

# R5.4 native electrical oracle. These 13 operating-point decks cover passive,
# independent/dependent-source, diode, BJT and MOSFET behavior. External ngspice
# comparison is registered separately when ngspice is available.
add_executable(copper_r5_spice_suite_tests tests/test_r5_spice_suite.c)
target_link_libraries(copper_r5_spice_suite_tests PRIVATE copper_core)
target_compile_definitions(copper_r5_spice_suite_tests PRIVATE
  COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_r5_spice_suite_tests)
add_test(NAME copper_r5_spice_native_suite
  COMMAND copper_r5_spice_suite_tests
    --json "${CMAKE_CURRENT_BINARY_DIR}/r5_spice_native.json")

# R5.5 metamorphic DFM invariants are deterministic and require no external
# EDA installation or third-party PCB corpus.
add_executable(copper_r5_dfm_metamorphic_tests tests/test_r5_dfm_metamorphic.c)
target_link_libraries(copper_r5_dfm_metamorphic_tests PRIVATE copper_core)
target_compile_definitions(copper_r5_dfm_metamorphic_tests PRIVATE
  COPPER_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
copper_apply_compile_policy(copper_r5_dfm_metamorphic_tests)
add_test(NAME copper_r5_dfm_metamorphic_tests
  COMMAND copper_r5_dfm_metamorphic_tests)

# Optional libFuzzer entry points for the S-expression IR and SPICE parsers.
# Enabled explicitly with Clang; fuzzing is not required for normal builds.
option(COPPER_BUILD_FUZZERS "Build Clang libFuzzer parser targets" OFF)
if(COPPER_BUILD_FUZZERS)
  if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "COPPER_BUILD_FUZZERS requires Clang with libFuzzer")
  endif()
  add_library(copper_fuzz_core STATIC ${COPPER_CORE_SOURCES})
  target_include_directories(copper_fuzz_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
  copper_apply_compile_policy(copper_fuzz_core)
  target_compile_options(copper_fuzz_core PRIVATE
    -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer)
  if(NOT MSVC)
    target_link_libraries(copper_fuzz_core PUBLIC m)
  endif()
  foreach(fuzzer IN ITEMS ir spice json)
    add_executable(copper_fuzz_${fuzzer} tests/fuzz/fuzz_${fuzzer}.c)
    target_link_libraries(copper_fuzz_${fuzzer} PRIVATE copper_fuzz_core)
    target_compile_options(copper_fuzz_${fuzzer} PRIVATE
      -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
    target_link_options(copper_fuzz_${fuzzer} PRIVATE
      -fsanitize=fuzzer,address,undefined)
  endforeach()
endif()

# R5 differential DRC scripts are standard-library Python tooling. Keep Python
# optional for native C builds, but register the deterministic test when found.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  target_compile_definitions(copper PRIVATE COPPER_PYTHON_EXECUTABLE="${Python3_EXECUTABLE}")
endif()
if(Python3_Interpreter_FOUND)
  add_test(NAME copper_r5_drc_tooling_tests
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/r5/test_r5_drc.py)
  add_test(NAME copper_r5_aux_tooling_tests
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/r5/test_r5_auxiliary.py)
  set_tests_properties(copper_r5_drc_tooling_tests copper_r5_aux_tooling_tests PROPERTIES
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
  if(COPPER_NGSPICE_EXECUTABLE)
    add_test(NAME copper_r5_ngspice_differential_suite
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/ngspice/r5/run_ngspice_suite.py
        --ngspice "${COPPER_NGSPICE_EXECUTABLE}"
        --native-exe $<TARGET_FILE:copper_r5_spice_suite_tests>
        --source-dir "${CMAKE_CURRENT_SOURCE_DIR}"
        --out-dir "${CMAKE_CURRENT_BINARY_DIR}/r5_ngspice_differential")
  endif()
endif()

# The native engineering workbench is a separate CLI layer over the shared
# deterministic core. Its integration suite exercises intake, catalogue
# discovery, oracle parsing, connectivity, DFM, physics, DC/AC analysis and
# CAM export/readback through a mock KiCad CLI, without requiring a live install.
add_executable(copper_workbench_mock_kicad_cli tests/workbench_mock_kicad_cli.c)
target_link_libraries(copper_workbench_mock_kicad_cli PRIVATE copper_core)
copper_apply_compile_policy(copper_workbench_mock_kicad_cli)
add_test(NAME copper_workbench_cli_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/copper_workbench_cli
    -DMOCK_KICAD_CLI=$<TARGET_FILE:copper_workbench_mock_kicad_cli>
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_workbench_cli.cmake)

add_test(NAME copper_cli_workflow_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/copper_cli_workflow
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_workflow.cmake)

add_test(NAME copper_cli_portable_json_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/portable_json_cli
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_portable_json.cmake)

add_test(NAME copper_cli_build_gate_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/copper_cli_build_gate
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_build_gate.cmake)

add_test(NAME copper_cli_build_e2e_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/copper_cli_build_e2e
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_build_e2e.cmake)

# KiCad JSON report parsing/classification is tested without requiring KiCad.
add_test(NAME copper_kicad_oracle_json_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/kicad_oracle_json_tests
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_kicad_oracle_json.cmake)

add_test(NAME copper_design_import_strict_parity_tests
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER_EXECUTABLE=$<TARGET_FILE:copper>
    -DCOPPER_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/design_import_strict_parity
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_design_import_strict_parity.cmake)

add_test(NAME copper_critical_native_integration
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER=$<TARGET_FILE:copper>
    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/critical_native_integration
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_critical_pass.cmake)
add_test(NAME copper_general_multilayer_scaling
  COMMAND ${CMAKE_COMMAND}
    -DCOPPER=$<TARGET_FILE:copper>
    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/general_multilayer_scaling
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_general_pass.cmake)
if(Python3_Interpreter_FOUND)
  # This acceptance script is invoked directly with the built Copper CLI.
  # Its main() guard keeps it safe to import during generic unittest discovery.
  add_test(NAME copper_local_intent_offline
    COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_local_intent_adapter.py
      $<TARGET_FILE:copper>)

  # Register the provider-independent Manus adapter suite in the normal CTest
  # run. It uses only captured fixtures and mocks; no API key or network needed.
  add_test(NAME copper_manus_runner_unit
    COMMAND ${Python3_EXECUTABLE} -m unittest discover
      -s ${CMAKE_CURRENT_SOURCE_DIR}/tests
      -p test_copper_manus_runner.py
      -v)
  add_test(NAME copper_manus_cli_unit
    COMMAND ${Python3_EXECUTABLE} -m unittest discover
      -s ${CMAKE_CURRENT_SOURCE_DIR}/tests
      -p test_copper_manus_cli.py
      -v)
  add_test(NAME copper_manus_cli_help
    COMMAND $<TARGET_FILE:copper> manus --help)

  set_tests_properties(
    copper_local_intent_offline copper_manus_runner_unit copper_manus_cli_unit
    PROPERTIES ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
endif()
