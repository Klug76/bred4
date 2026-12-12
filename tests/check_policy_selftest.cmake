# check_policy_selftest.cmake — the policy scripts must fail on the rules
# they claim to enforce and pass on the sanctioned forms. Builds throwaway
# source trees under the build directory and runs every policy on them.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P <this script>

cmake_minimum_required(VERSION 3.28)

if (NOT DEFINED BRED4_SOURCE_DIR)
  message(FATAL_ERROR "policy selftest: BRED4_SOURCE_DIR not provided")
endif()

set(tests_dir "${BRED4_SOURCE_DIR}/tests")
set(root "${CMAKE_CURRENT_BINARY_DIR}/policy_selftest")
file(REMOVE_RECURSE "${root}")

set(failures "")

function(case_file case_root rel content)
  set(path "${case_root}/${rel}")
  get_filename_component(dir "${path}" DIRECTORY)
  file(MAKE_DIRECTORY "${dir}")
  file(WRITE "${path}" "${content}")
endfunction()

# run_case(<name> <script> <case_root> <expect_ok> <message_substring>)
function(run_case name script case_root expect_ok match)
  execute_process(
    COMMAND ${CMAKE_COMMAND} "-DBRED4_SOURCE_DIR=${case_root}" -P "${script}"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
  set(text "${out}${err}")
  set(ok FALSE)
  if (expect_ok)
    if (rc EQUAL 0)
      set(ok TRUE)
    endif()
  else()
    if (NOT rc EQUAL 0 AND text MATCHES "${match}")
      set(ok TRUE)
    endif()
  endif()
  if (NOT ok)
    string(APPEND failures
      "  ${name}: rc=${rc}, expected ${expect_ok}, match '${match}'\n")
    set(failures "${failures}" PARENT_SCOPE)
  endif()
endfunction()

function(run_junit_case name xml expect_ok match)
  set(case_root "${root}/${name}")
  case_file("${case_root}" "junit.xml" "${xml}")
  execute_process(
    COMMAND ${CMAKE_COMMAND}
            "-DBRED4_CTEST_JUNIT=${case_root}/junit.xml"
            -P "${tests_dir}/check_ctest_skips.cmake"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
  set(text "${out}${err}")
  set(ok FALSE)
  if (expect_ok)
    if (rc EQUAL 0)
      set(ok TRUE)
    endif()
  else()
    if (NOT rc EQUAL 0 AND text MATCHES "${match}")
      set(ok TRUE)
    endif()
  endif()
  if (NOT ok)
    set(failures "${failures}  ${name}: rc=${rc}, match '${match}'\n"
        PARENT_SCOPE)
  endif()
endfunction()

# ── core purity ─────────────────────────────────────────────────────

set(cp "${root}/core_pure_good")
case_file("${cp}" "src/core/ok.h" "#pragma once\n")
case_file("${cp}" "src/core/main.c"
  [=[#include <stdint.h>
#include "core/ok.h"
int main(void) { return 0; }
]=])
case_file("${cp}" "src/core/lex/brd_lex_vm_blob.c"
  [=[#include <pthread.h>
]=])
run_case(core_pure_good "${tests_dir}/check_core_pure.cmake" "${cp}" TRUE "")

set(cp "${root}/core_pure_bad_system")
case_file("${cp}" "src/core/main.c" [=[#include <windows.h>
]=])
run_case(core_pure_bad_system "${tests_dir}/check_core_pure.cmake" "${cp}"
         FALSE "windows\\.h")

set(cp "${root}/core_pure_bad_pthread")
case_file("${cp}" "src/core/other.c" [=[#include <pthread.h>
]=])
run_case(core_pure_bad_pthread "${tests_dir}/check_core_pure.cmake" "${cp}"
         FALSE "pthread\\.h")

set(cp "${root}/core_pure_escape")
case_file("${cp}" "src/outside.h" "#pragma once\n")
case_file("${cp}" "src/core/main.c" [=[#include "../outside.h"
]=])
run_case(core_pure_escape "${tests_dir}/check_core_pure.cmake" "${cp}"
         FALSE "outside\\.h")

# ── core layers ─────────────────────────────────────────────────────

set(cl "${root}/core_layers_good")
case_file("${cl}" "src/core/foo.h" "#pragma once\n")
case_file("${cl}" "src/core/main.c" [=[#include "core/foo.h"
]=])
run_case(core_layers_good "${tests_dir}/check_core_layers.cmake" "${cl}" TRUE "")

set(cl "${root}/core_layers_bad")
case_file("${cl}" "src/core/main.c" [=[#include "core/nope.h"
]=])
run_case(core_layers_bad "${tests_dir}/check_core_layers.cmake" "${cl}"
         FALSE "does not resolve")

# ── test hermeticity ────────────────────────────────────────────────

set(th "${root}/hermetic_good")
case_file("${th}" "tests/good_test.c"
  [=[static double t(void) { return test_now_ms(); }
]=])
run_case(hermetic_good "${tests_dir}/check_test_hermetic.cmake" "${th}" TRUE "")

set(th "${root}/hermetic_bad")
case_file("${th}" "tests/bad_test.c"
  [=[void f(void) { QueryPerformanceCounter(0); Sleep(1); EmptyClipboard(); }
]=])
run_case(hermetic_bad "${tests_dir}/check_test_hermetic.cmake" "${th}"
         FALSE "bad_test\\.c")

set(th "${root}/hermetic_bench")
case_file("${th}" "tests/bench_tool.c"
  [=[void f(void) { QueryPerformanceCounter(0); }
]=])
run_case(hermetic_bench "${tests_dir}/check_test_hermetic.cmake" "${th}" TRUE "")

# ── filesystem policy (win) ─────────────────────────────────────────

set(fw "${root}/fs_win_owner")
case_file("${fw}" "src/platform/win32/win_file_io.c"
  [=[void f(void) { CopyFileW(0, 0, 0); }
]=])
run_case(fs_win_owner "${tests_dir}/check_fs_policy.cmake" "${fw}" TRUE "")

set(fw "${root}/fs_win_sub")
case_file("${fw}" "src/platform/win32/sub/evil.c"
  [=[void f(void) { CopyFileW(0, 0, 0); }
]=])
run_case(fs_win_sub "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "sub/evil\\.c")

set(fw "${root}/fs_win_moved_owner")
case_file("${fw}" "src/platform/win32/sub/win_file_io.c"
  [=[void f(void) { CopyFileW(0, 0, 0); }
]=])
run_case(fs_win_moved_owner "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "sub/win_file_io\\.c")

set(fw "${root}/fs_win_canonical_ok")
case_file("${fw}" "src/platform/win32/win_main.c"
  [=[void f(void) { win_path_canonical(0); }
]=])
run_case(fs_win_canonical_ok "${tests_dir}/check_fs_policy.cmake" "${fw}" TRUE "")

set(fw "${root}/fs_win_canonical_bad")
case_file("${fw}" "src/platform/win32/sub/win_session.c"
  [=[void f(void) { win_path_canonical(0); }
]=])
run_case(fs_win_canonical_bad "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "sub/win_session\\.c")

# ── filesystem policy (mac) ─────────────────────────────────────────

set(fm "${root}/fs_mac_owner")
case_file("${fm}" "src/platform/mac/io/FileWriter.swift"
  [=[func f() { try "".write(to: url, atomically: true, encoding: .utf8) }
]=])
run_case(fs_mac_owner "${tests_dir}/check_fs_policy_mac.cmake" "${fm}" TRUE "")

set(fm "${root}/fs_mac_moved")
case_file("${fm}" "src/platform/mac/app/FileWriter.swift"
  [=[func f() { try "".write(to: url, atomically: true, encoding: .utf8) }
]=])
run_case(fs_mac_moved "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "app/FileWriter\\.swift")

# ── filesystem policy (tty) ─────────────────────────────────────────

set(ft "${root}/fs_tty_owner")
case_file("${ft}" "src/platform/tty/tty_file_io.c"
  [=[void f(void) { readlink("x", 0, 0); }
]=])
run_case(fs_tty_owner "${tests_dir}/check_fs_policy_tty.cmake" "${ft}" TRUE "")

set(ft "${root}/fs_tty_bad")
case_file("${ft}" "src/platform/tty/tty_app.c"
  [=[void f(void) { readlink("x", 0, 0); }
]=])
run_case(fs_tty_bad "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "tty_app\\.c")

# ── ctest skip parser ───────────────────────────────────────────────

run_junit_case(junit_ok
  [=[<testsuites><testsuite name="x" tests="1" skipped="0"></testsuite></testsuites>
]=] TRUE "")

run_junit_case(junit_skipped
  [=[<testsuites><testsuite name="x" tests="1" skipped="1"><testcase name="test_skipped" status="notrun"><skipped message="SKIP_RETURN_CODE=77"/></testcase></testsuite></testsuites>
]=] FALSE "test_skipped")

run_junit_case(junit_no_attr
  [=[<testsuites><testsuite name="x" tests="1"></testsuite></testsuites>
]=] FALSE "skipped attribute")

if (failures)
  message(FATAL_ERROR "policy selftest FAILED:\n${failures}")
endif()

message(STATUS "policy selftest: OK")
