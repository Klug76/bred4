# check_core_pure.cmake — src/core must stay platform-free.
#
# Deny by default: every <...> include must be on the C system allowlist
# (the single exception is the documented Apple-clang pthread fallback in
# lex/brd_lex_vm_blob.c), and every "..." include must resolve inside
# src/core. Invoked as:
#   cmake -DBRED4_SOURCE_DIR=<project root> -P <this script>

cmake_minimum_required(VERSION 3.28)

if (NOT DEFINED BRED4_SOURCE_DIR)
  message(FATAL_ERROR "core purity check: BRED4_SOURCE_DIR not provided")
endif()

set(core_dir "${BRED4_SOURCE_DIR}/src/core")
file(GLOB_RECURSE CORE_FILES
    "${core_dir}/*.c"
    "${core_dir}/*.h")

if (NOT CORE_FILES)
  message(FATAL_ERROR "core purity check: no files found under src/core")
endif()

set(allowed_system
    stdint.h string.h stdlib.h stdbool.h stddef.h stdio.h stdatomic.h
    limits.h threads.h math.h inttypes.h errno.h ctype.h assert.h)

# Apple clang has no C11 <threads.h>; the blob TU carries a documented
# pthread shim. Scoped by path on purpose: no other core file may do this.
set(pthread_owner "lex/brd_lex_vm_blob.c")

file(REAL_PATH "${core_dir}" core_real)
file(TO_CMAKE_PATH "${core_real}" core_real)

set(violations "")

# Resolves a quoted include the way the compiler does: the including
# file's directory, then the "core/"-prefixed root, then a unique
# basename. Empty when unresolved.
function(resolve_core_include src_file inc out)
  set(${out} "" PARENT_SCOPE)
  get_filename_component(src_dir "${src_file}" DIRECTORY)
  if (EXISTS "${src_dir}/${inc}" AND NOT IS_DIRECTORY "${src_dir}/${inc}")
    set(${out} "${src_dir}/${inc}" PARENT_SCOPE)
    return()
  endif()
  if (inc MATCHES "^core/")
    string(SUBSTRING "${inc}" 5 -1 stripped)
    if (EXISTS "${core_dir}/${stripped}"
        AND NOT IS_DIRECTORY "${core_dir}/${stripped}")
      set(${out} "${core_dir}/${stripped}" PARENT_SCOPE)
      return()
    endif()
  endif()
  if (EXISTS "${core_dir}/${inc}" AND NOT IS_DIRECTORY "${core_dir}/${inc}")
    set(${out} "${core_dir}/${inc}" PARENT_SCOPE)
    return()
  endif()
  get_filename_component(base "${inc}" NAME)
  file(GLOB_RECURSE cands "${core_dir}/${base}")
  list(LENGTH cands cand_n)
  if (cand_n EQUAL 1)
    set(${out} "${cands}" PARENT_SCOPE)
  endif()
endfunction()

foreach(f ${CORE_FILES})
  file(RELATIVE_PATH rel "${core_dir}" "${f}")
  file(READ "${f}" content)

  string(REGEX MATCHALL "(^|\n)[ \t]*#include[ \t]*<([^>\n]+)>" angles
         "${content}")
  foreach(m IN LISTS angles)
    string(REGEX REPLACE "#include[ \t]*<([^>\n]+)>" "\\1" inc "${m}")
    string(STRIP "${inc}" inc)
    if (inc IN_LIST allowed_system)
      continue()
    endif()
    if (inc STREQUAL "pthread.h" AND rel STREQUAL pthread_owner)
      continue()
    endif()
    string(APPEND violations "  ${rel}: system header <${inc}>\n")
  endforeach()

  string(REGEX MATCHALL "(^|\n)[ \t]*#include[ \t]*\"([^\"\n]+)\"" quotes
         "${content}")
  foreach(m IN LISTS quotes)
    string(REGEX REPLACE "#include[ \t]*\"([^\"\n]+)\"" "\\1" inc "${m}")
    string(STRIP "${inc}" inc)
    if (inc MATCHES "^\\.\\./|^\\.\\.\\\\|^/|^[A-Za-z]:")
      string(APPEND violations "  ${rel}: path include \"${inc}\"\n")
      continue()
    endif()
    resolve_core_include("${f}" "${inc}" resolved)
    if (resolved STREQUAL "")
      string(APPEND violations "  ${rel}: unresolved include \"${inc}\"\n")
      continue()
    endif()
    file(REAL_PATH "${resolved}" resolved_real)
    file(TO_CMAKE_PATH "${resolved_real}" resolved_real)
    string(FIND "${resolved_real}/" "${core_real}/" prefix)
    if (NOT prefix EQUAL 0)
      string(APPEND violations
             "  ${rel}: include \"${inc}\" escapes src/core\n")
    endif()
  endforeach()
endforeach()

if (violations)
  message(FATAL_ERROR "core purity check FAILED:\n${violations}")
endif()

message(STATUS "core purity check: OK (${CORE_FILES})")
