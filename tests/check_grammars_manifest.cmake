# Every local file recorded in tools/grammars/manifest.json must exist
# with the recorded bytes/sha256. Python is used because CMake 3.28
# string(JSON) cannot enumerate object keys.
cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED PYTHON OR NOT DEFINED SOURCE_DIR)
  message(FATAL_ERROR "PYTHON and SOURCE_DIR are required")
endif()

execute_process(
  COMMAND ${PYTHON} -I -B ${SOURCE_DIR}/tools/check_grammars_manifest.py
  WORKING_DIRECTORY ${SOURCE_DIR}
  RESULT_VARIABLE rc
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "grammars manifest is out of date (exit ${rc})\n"
                      "${out}${err}")
endif()
message(STATUS "${out}")
