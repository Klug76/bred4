# check_test_hermetic.cmake — tests must not depend on the desktop focus,
# keyboard state, user settings or the system clipboard.
# Invoked as:
#   cmake -DBRED4_SOURCE_DIR=<project root> -P <this script>

cmake_minimum_required(VERSION 3.28)

if (NOT DEFINED BRED4_SOURCE_DIR)
  message(FATAL_ERROR "test hermetic check: BRED4_SOURCE_DIR not provided")
endif()

file(GLOB TEST_FILES "${BRED4_SOURCE_DIR}/tests/*.c"
                      "${BRED4_SOURCE_DIR}/tests/*.h")
file(GLOB TEST_SWIFT "${BRED4_SOURCE_DIR}/tests/*.swift")
if (NOT TEST_FILES AND NOT TEST_SWIFT)
  message(FATAL_ERROR "test hermetic check: no files found under tests")
endif()

set(forbidden
    "SetFocus\\("
    "SetForegroundWindow\\("
    "SetActiveWindow\\("
    "BringWindowToTop\\("
    "GetFocus\\("
    "GetKeyState\\("
    "GetAsyncKeyState\\("
    "GetMessageTime\\("
    "GetDoubleClickTime\\("
    "SystemParametersInfo"
    "SetKeyboardState\\("
    "GetSystemMetrics\\("
    "MessageBox\\("
    "TaskDialog"
    "OpenClipboard"
    "GetClipboardData"
    "SetClipboardData"
    "CloseClipboard"
    "popen\\("
    "system\\("
    "execl"
    "execv"
    "posix_spawn")

# mac tests drive the hidden EditView through the mac_edit_debug_* seams:
# no shared application, no window ordering, no desktop focus, no system
# pasteboard, no reading of user defaults.
set(swift_forbidden
    "NSApplication\\.shared"
    "NSApplicationMain"
    "NSApp\\."
    "makeKeyAndOrderFront"
    "orderFront"
    "NSRunningApplication"
    "NSScreen"
    "CGEvent"
    "NSPasteboard"
    "NSWorkspace"
    "UserDefaults"
    "activateIgnoringOtherApps"
    "setAccessibilityFocus")

set(offenders "")
# Generated corpus text (test_edit_replay_data.c) quotes real history as
# inert string literals: the tokens it carries are data, not API calls.
set(data_only "test_edit_replay_data.c")
foreach(f ${TEST_FILES})
  get_filename_component(f_name "${f}" NAME)
  if (f_name IN_LIST data_only)
    continue()
  endif()
  file(READ "${f}" content)
  foreach(pat ${forbidden})
    if (content MATCHES "${pat}")
      list(APPEND offenders "  ${f}: ${pat}")
    endif()
  endforeach()
endforeach()
foreach(f ${TEST_SWIFT})
  file(READ "${f}" content)
  foreach(pat ${swift_forbidden})
    if (content MATCHES "${pat}")
      list(APPEND offenders "  ${f}: ${pat}")
    endif()
  endforeach()
endforeach()

if (offenders)
  string(REPLACE ";" "\n" offenders_text "${offenders}")
  message(FATAL_ERROR
          "test hermetic check FAILED (use the win_edit/mac_edit seams):\n"
          "${offenders_text}")
endif()

message(STATUS "test hermetic check: OK (${TEST_FILES}; ${TEST_SWIFT})")
