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

# Identifier-boundary call match: "open(" must not hit brd_doc_open(, and
# "remove(" must not hit brd_mru_remove(. One alternation pass per file
# keeps the regex cost bounded on the multi-megabyte generated blobs.
function(policy_calls_in text tokens out)
  set(names "")
  foreach(tok IN LISTS tokens)
    string(REPLACE "(" "" name "${tok}")
    list(APPEND names "${name}")
  endforeach()
  string(REPLACE ";" "|" alt "${names}")
  string(REGEX MATCHALL "(^|[^A-Za-z0-9_])(${alt})[ \t]*\\(" hits "${text}")
  set(found "")
  foreach(h IN LISTS hits)
    string(REGEX REPLACE "^[^A-Za-z0-9_]+" "" name "${h}")
    string(REGEX REPLACE "[ \t]*\\($" "" name "${name}")
    list(APPEND found "${name}")
  endforeach()
  if(found)
    list(REMOVE_DUPLICATES found)
  endif()
  set(${out} "${found}" PARENT_SCOPE)
endfunction()

set(core_fs_calls
    "fopen(" "freopen(" "fopen_s(" "freopen_s(" "tmpfile(" "tmpfile_s("
    "tmpnam(" "tempnam(" "open(" "openat(" "open64("
    "stat(" "lstat(" "fstat(" "fstatat(" "access("
    "unlink(" "remove(" "rename(" "mkdir(" "rmdir("
    "opendir(" "readdir(" "readdir_r(" "closedir(" "readlink(" "realpath("
    "truncate(" "ftruncate(" "chmod(" "fchmod(" "chown(" "fchown("
    "utimes(" "futimes(" "futimens(" "utimensat(" "link(" "symlink("
    "mkfifo(" "mkstemp(" "mkostemp(" "mkstemps(" "mkostemps(" "mkdtemp("
    "_open(" "_sopen(" "_wsopen(" "_wopen(" "_creat(" "_wcreat("
    "_stat(" "_wstat(" "_utime(" "_wutime(" "_wfopen(" "_wfsopen("
    "CreateFileW(" "CreateFileA(" "popen(" "system(")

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

  # lex/types holds generated data tables (byte blobs), not executable
  # code: a byte sequence cannot call a function, and the generators are
  # checked by generated_tables/generated_lex_vm. Scanning the ~24 MB of
  # blobs would dominate the policy runtime.
  if (NOT rel MATCHES "^lex/types/")
    policy_calls_in("${content}" "${core_fs_calls}" calls)
    foreach(api IN LISTS calls)
      string(APPEND violations
             "  ${rel}: filesystem call '${api}(' is forbidden in core\n")
    endforeach()
  endif()
endforeach()

if (violations)
  message(FATAL_ERROR "core purity check FAILED:\n${violations}")
endif()

message(STATUS "core purity check: OK (${CORE_FILES})")
