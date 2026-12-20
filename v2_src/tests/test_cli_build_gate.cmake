if(NOT DEFINED COPPER_EXECUTABLE OR NOT DEFINED WORK_ROOT)
  message(FATAL_ERROR "COPPER_EXECUTABLE and WORK_ROOT are required")
endif()
file(REMOVE_RECURSE "${WORK_ROOT}")
file(MAKE_DIRECTORY "${WORK_ROOT}")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" new gate_test.kicad_sch
  WORKING_DIRECTORY "${WORK_ROOT}"
  RESULT_VARIABLE new_result
  OUTPUT_VARIABLE new_output
  ERROR_VARIABLE new_error)
if(NOT new_result EQUAL 0)
  message(FATAL_ERROR "copper new failed: ${new_error}\n${new_output}")
endif()
set(project_dir "${WORK_ROOT}/gate_test")
set(config_file "${project_dir}/.copper/build.json")
if(NOT EXISTS "${config_file}")
  message(FATAL_ERROR "copper new did not create .copper/build.json")
endif()
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" build
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE build_result
  OUTPUT_VARIABLE build_output
  ERROR_VARIABLE build_error)
if(build_result EQUAL 0)
  message(FATAL_ERROR "copper build unexpectedly ran with an empty/incomplete config")
endif()
if(NOT "${build_error}${build_output}" MATCHES "explicit integer")
  message(FATAL_ERROR "Build should stop at explicit board dimensions, got:\n${build_error}\n${build_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" build --not-a-real-option
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE unknown_build_result
  OUTPUT_VARIABLE unknown_build_output
  ERROR_VARIABLE unknown_build_error)
if(NOT unknown_build_result EQUAL 64 OR
   NOT "${unknown_build_error}${unknown_build_output}" MATCHES "unknown build option")
  message(FATAL_ERROR "Unknown build options must be rejected explicitly: ${unknown_build_error}\n${unknown_build_output}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" debug --not-a-real-topic
  WORKING_DIRECTORY "${project_dir}"
  RESULT_VARIABLE unknown_debug_result
  OUTPUT_VARIABLE unknown_debug_output
  ERROR_VARIABLE unknown_debug_error)
if(NOT unknown_debug_result EQUAL 64 OR
   NOT "${unknown_debug_error}${unknown_debug_output}" MATCHES "unknown debug option")
  message(FATAL_ERROR "Unknown debug options must be rejected explicitly: ${unknown_debug_error}\n${unknown_debug_output}")
endif()

message(STATUS "Copper CLI build correctly blocks incomplete build configuration")
