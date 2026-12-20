if(NOT DEFINED COPPER_EXECUTABLE OR NOT EXISTS "${COPPER_EXECUTABLE}")
  message(FATAL_ERROR "COPPER_EXECUTABLE is missing")
endif()
if(NOT DEFINED COPPER_SOURCE_DIR OR NOT IS_DIRECTORY "${COPPER_SOURCE_DIR}")
  message(FATAL_ERROR "COPPER_SOURCE_DIR is missing")
endif()
if(NOT DEFINED COPPER_WORK_DIR)
  message(FATAL_ERROR "COPPER_WORK_DIR is missing")
endif()

# Windows Release builds can spend longer than 15 seconds initializing a fresh
# project under load or while filesystem scanners inspect generated files.
# Keep this as a bounded subprocess timeout without weakening test assertions.
set(COPPER_CLI_COMMAND_TIMEOUT 60)

file(REMOVE_RECURSE "${COPPER_WORK_DIR}")
file(MAKE_DIRECTORY "${COPPER_WORK_DIR}")
set(project_parent "${COPPER_WORK_DIR}/projects")
set(project_dir "${project_parent}/PhysicsCli")
file(MAKE_DIRECTORY "${project_parent}")

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" project create "${project_parent}" PhysicsCli
  RESULT_VARIABLE create_result
  OUTPUT_VARIABLE create_stdout
  ERROR_VARIABLE create_stderr
  TIMEOUT ${COPPER_CLI_COMMAND_TIMEOUT})
if(NOT create_result EQUAL 0)
  message(FATAL_ERROR "Copper project create failed (${create_result})\n${create_stdout}\n${create_stderr}")
endif()

set(board "${COPPER_SOURCE_DIR}/tests/fixtures/physics_cli/one_track.kicad_pcb")
execute_process(
  COMMAND "${COPPER_EXECUTABLE}" user physics board "${board}"
    --copper-thickness-nm 35000
    --temperature-milli-c 20000
    --project "${project_dir}"
  RESULT_VARIABLE physics_result
  OUTPUT_VARIABLE physics_stdout
  ERROR_VARIABLE physics_stderr
  TIMEOUT ${COPPER_CLI_COMMAND_TIMEOUT})
if(NOT physics_result EQUAL 0)
  message(FATAL_ERROR "Copper physics CLI failed (${physics_result})\n${physics_stdout}\n${physics_stderr}")
endif()
if(NOT physics_stdout MATCHES "1/1 straight tracks analyzed; coverage=UNVERIFIED")
  message(FATAL_ERROR "Physics CLI summary is not as expected\n${physics_stdout}")
endif()

set(report "${project_dir}/.copper/reports/pcb_physics_R000001.txt")
if(NOT EXISTS "${report}")
  message(FATAL_ERROR "Physics report was not created: ${report}")
endif()
file(READ "${report}" report_text)
if(NOT report_text MATCHES "19702857142\.\.19702857143")
  message(FATAL_ERROR "Expected outward-rounded resistance interval missing\n${report_text}")
endif()
if(NOT report_text MATCHES "Coverage: UNVERIFIED")
  message(FATAL_ERROR "Report incorrectly claims complete physical validation\n${report_text}")
endif()

execute_process(
  COMMAND "${COPPER_EXECUTABLE}" project status "${project_dir}"
  RESULT_VARIABLE status_result
  OUTPUT_VARIABLE status_stdout
  ERROR_VARIABLE status_stderr
  TIMEOUT ${COPPER_CLI_COMMAND_TIMEOUT})
if(NOT status_result EQUAL 0)
  message(FATAL_ERROR "Copper project status failed (${status_result})\n${status_stdout}\n${status_stderr}")
endif()
if(NOT status_stdout MATCHES "result\.physics_report")
  message(FATAL_ERROR "Physics report was not registered in Design State\n${status_stdout}")
endif()
if(NOT status_stdout MATCHES "Manufacturing readiness: NO")
  message(FATAL_ERROR "UNVERIFIED physics incorrectly enabled manufacturing readiness\n${status_stdout}")
endif()

message(STATUS "Copper PCB physics CLI passed: 10 mm segment = 19702857142..19702857143 pOhm; Design State correctly remains UNVERIFIED")
file(REMOVE_RECURSE "${COPPER_WORK_DIR}")
