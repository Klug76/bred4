# Blocking ctest gate: a skipped test is a failure.
#
# ctest marks a test with SKIP_RETURN_CODE as "Skipped" and still exits 0.
# A blocking run must exercise the full stack, so the gate runs ctest with
# --output-junit and this script rejects a non-zero testsuite skipped count.
#
# Usage: cmake -DBRED4_CTEST_JUNIT=<file> -P check_ctest_skips.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED BRED4_CTEST_JUNIT OR BRED4_CTEST_JUNIT STREQUAL "")
  message(FATAL_ERROR "BRED4_CTEST_JUNIT is not set")
endif()
if(NOT EXISTS "${BRED4_CTEST_JUNIT}")
  message(FATAL_ERROR "ctest JUnit output not found: ${BRED4_CTEST_JUNIT}")
endif()

file(READ "${BRED4_CTEST_JUNIT}" xml)
string(REGEX MATCH "skipped=\"([0-9]+)\"" skipped_attr "${xml}")
if(skipped_attr STREQUAL "")
  message(FATAL_ERROR
          "ctest JUnit output has no testsuite skipped attribute")
endif()
set(skipped_count "${CMAKE_MATCH_1}")

if(NOT skipped_count EQUAL 0)
  string(REGEX MATCHALL "<testcase name=\"[^\"]+\"[^>]*status=\"notrun\""
         notrun_tags "${xml}")
  set(names "")
  foreach(tag IN LISTS notrun_tags)
    string(REGEX REPLACE "^<testcase name=\"([^\"]+)\".*$" "\\1" name "${tag}")
    string(APPEND names "\n  ${name}")
  endforeach()
  message(FATAL_ERROR
          "ctest gate: ${skipped_count} skipped test(s):${names}")
endif()

message(STATUS "release gate: no skipped tests")
