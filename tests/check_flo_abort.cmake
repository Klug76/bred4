# check_flo_abort.cmake — the shipped-mode pool must abort (never corrupt)
# on misuse. Invoked as:
#   cmake -DHELPER=<test_flo_abort> -DCASE=<double_free|foreign_handle>
#         -P tests/check_flo_abort.cmake

if (NOT DEFINED HELPER OR NOT DEFINED CASE)
  message(FATAL_ERROR "flo abort check: HELPER/CASE not provided")
endif ()

execute_process(COMMAND "${HELPER}" "${CASE}"
                RESULT_VARIABLE rc ERROR_VARIABLE err OUTPUT_QUIET)

# A process killed by a signal reports a string, not a code, on POSIX.
if ("${rc}" STREQUAL "0")
  message(FATAL_ERROR "${CASE}: expected an abort, exit code 0")
endif ()
if (NOT err MATCHES "FloPool invariant:")
  message(FATAL_ERROR "${CASE}: no invariant message, stderr:\n${err}")
endif ()

message(STATUS "flo abort check ${CASE}: OK (rc=${rc})")
