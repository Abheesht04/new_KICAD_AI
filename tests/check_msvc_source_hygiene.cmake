# Catch unsafe C-runtime calls and literal narrowing casts that have already
# caused MSVC /W4 /WX build failures in this source tree.
if(NOT DEFINED COPPER_SOURCE_DIR)
  message(FATAL_ERROR "COPPER_SOURCE_DIR is required")
endif()
file(GLOB_RECURSE source_files
  "${COPPER_SOURCE_DIR}/*.c"
  "${COPPER_SOURCE_DIR}/*.h")
set(failures "")
foreach(path IN LISTS source_files)
  file(READ "${path}" source)
  if(source MATCHES "(^|[^A-Za-z0-9_])(strcpy|strncpy|strcat|strncat|sprintf|vsprintf|gets)[ \t\r\n]*\\(")
    string(APPEND failures "\n  unsafe CRT call: ${path}")
  endif()
  string(REPLACE "\\" "/" normalized_path "${path}")
  if(normalized_path MATCHES "/tests/.*\\.c$" AND
     source MATCHES "(^|[^A-Za-z0-9_])fopen[ \t\r\n]*\\(")
    string(APPEND failures "\n  unsafe test CRT call (use the filesystem abstraction): ${path}")
  endif()
  if(source MATCHES "\\((signed[ \t]+)?char\\)[ \t]*0x[89a-fA-F][0-9a-fA-F]")
    string(APPEND failures "\n  narrowing signed-char hex literal: ${path}")
  endif()
endforeach()
if(NOT failures STREQUAL "")
  message(FATAL_ERROR "MSVC source hygiene checks failed:${failures}")
endif()
message(STATUS "MSVC source hygiene passed (${source_files})")
