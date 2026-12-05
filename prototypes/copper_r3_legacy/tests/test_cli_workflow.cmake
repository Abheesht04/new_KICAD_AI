if(NOT DEFINED COPPER_EXECUTABLE OR NOT DEFINED WORK_ROOT)
  message(FATAL_ERROR "Missing CLI test configuration")
endif()

file(REMOVE_RECURSE "${WORK_ROOT}")
file(MAKE_DIRECTORY "${WORK_ROOT}")

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" new power_stage.kicad_sch
  WORKING_DIRECTORY "${WORK_ROOT}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE error
)

if(NOT result EQUAL 0)
  message(FATAL_ERROR "Project creation failed: ${error}")
endif()

set(project "${WORK_ROOT}/power_stage")

foreach(path
    "${project}/power_stage.kicad_pro"
    "${project}/power_stage.kicad_sch"
    "${project}/power_stage.kicad_pcb"
    "${project}/.copper/design_state.json"
    "${project}/.copper/intents")

  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Missing project output: ${path}")
  endif()
endforeach()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" design
          "Create a 5V voltage divider"
  WORKING_DIRECTORY "${project}"
  RESULT_VARIABLE result
  OUTPUT_VARIABLE output
  ERROR_VARIABLE error
)

if(NOT result EQUAL 0)
  message(FATAL_ERROR "Design capture failed: ${error}")
endif()

set(request_file
    "${project}/.copper/derived/design_request.draft.json")

if(NOT EXISTS "${request_file}")
  message(FATAL_ERROR "Request draft was not generated")
endif()

file(READ "${request_file}" request_json)

if(NOT request_json MATCHES "needs_structuring")
  message(FATAL_ERROR "Prompt must remain unstructured")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" new power_stage.kicad_sch
  WORKING_DIRECTORY "${WORK_ROOT}"
  RESULT_VARIABLE duplicate_result
)

if(duplicate_result EQUAL 0)
  message(FATAL_ERROR "Existing project was overwritten")
endif()

message(STATUS "Copper CLI new/design workflow passed")
