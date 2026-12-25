# Document-swap policy for the main window TUs.
#
# win_session_install_* frees the outgoing BrdDoc and BrdFile. A pane that
# still points at that document is a use-after-free waiting for the next
# synchronous notification (BRED4WM_SCAN_DONE is sent from lex_prime while the
# install pass runs). Every install call must therefore be preceded by
# panes_detach_doc(): detach both panes, install the new pair, attach.
#
# One detach covers the install that follows it; a second install in the same
# file needs its own detach after the first one. Comments and strings count as
# occurrences, as in the other policy scripts.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P check_doc_swap_policy.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT BRED4_SOURCE_DIR)
  message(FATAL_ERROR "doc swap policy: BRED4_SOURCE_DIR is not set")
endif()

set(platform_dir "${BRED4_SOURCE_DIR}/src/platform/win32")
set(swap_files
    "${platform_dir}/win_main.c"
    "${platform_dir}/win_main_save.c"
    "${platform_dir}/win_main_recovery.c")

foreach(file IN LISTS swap_files)
  if(NOT EXISTS "${file}")
    message(FATAL_ERROR "doc swap policy: ${file} is missing")
  endif()
endforeach()

set(failures "")
foreach(file IN LISTS swap_files)
  file(READ "${file}" text)
  string(LENGTH "${text}" len)
  set(cursor 0)
  while(cursor LESS len)
    string(SUBSTRING "${text}" ${cursor} -1 tail)
    string(FIND "${tail}" "win_session_install_" rel)
    if(rel EQUAL -1)
      break()
    endif()
    math(EXPR at "${cursor} + ${rel}")
    # A call has only the function-name tail and an optional gap before "(".
    # Mentions in comments (win_session_install_* ...) do not match.
    # A call has only the function-name tail and an optional gap before "(".
    # Mentions in comments (win_session_install_* ...) do not match.
    string(SUBSTRING "${tail}" ${rel} -1 fromcall)
    string(REGEX MATCH "^win_session_install_[A-Za-z_]*[ \t]*[(]" call "${fromcall}")
    if(call STREQUAL "")
      math(EXPR cursor "${at} + 1")
      continue()
    endif()
    string(SUBSTRING "${text}" ${cursor} ${rel} before)
    string(FIND "${before}" "panes_detach_doc" detach)
    if(detach EQUAL -1)
      get_filename_component(short "${file}" NAME)
      string(APPEND failures
        "  ${short}: win_session_install_ at byte ${at} is not preceded by"
        " panes_detach_doc()\n")
      break()
    endif()
    math(EXPR cursor "${at} + 1")
  endwhile()
endforeach()

if(failures)
  message(FATAL_ERROR
    "doc swap policy: a pane may outlive the document it draws\n${failures}")
endif()
message(STATUS "doc swap policy: ok")
