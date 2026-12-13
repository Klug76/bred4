# check_test_hermetic.cmake — tests must not depend on the desktop focus,
# keyboard state, user settings, the system clipboard or a real clock
# (test_now_ms in test_timing.h is the only sanctioned wall-clock seam).
# Invoked as:
#   cmake -DBRED4_SOURCE_DIR=<project root> -P <this script>

cmake_minimum_required(VERSION 3.28)

if (NOT DEFINED BRED4_SOURCE_DIR)
  message(FATAL_ERROR "test hermetic check: BRED4_SOURCE_DIR not provided")
endif()

set(tests_dir "${BRED4_SOURCE_DIR}/tests")
file(GLOB_RECURSE TEST_FILES
     "${tests_dir}/*.c"
     "${tests_dir}/*.h")
file(GLOB_RECURSE TEST_SWIFT "${tests_dir}/*.swift")
if (NOT TEST_FILES AND NOT TEST_SWIFT)
  message(FATAL_ERROR "test hermetic check: no files found under tests")
endif()

set(forbidden
    "SetFocus\\("
    "SetForegroundWindow\\("
    "SetActiveWindow\\("
    "BringWindowToTop\\("
    "GetFocus\\("
    "GetForegroundWindow\\("
    "GetKeyState\\("
    "GetAsyncKeyState\\("
    "GetKeyboardState\\("
    "GetCursorPos\\("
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
    "EmptyClipboard"
    "IsClipboardFormatAvailable"
    "OleGetClipboard"
    "GetClipboardSequenceNumber"
    "popen\\("
    "system\\("
    "execl"
    "execv"
    "posix_spawn")

set(clock_forbidden
    "QueryPerformanceCounter"
    "QueryPerformanceFrequency"
    "Sleep\\("
    "(^|[^A-Za-z0-9_])time\\("
    "(^|[^A-Za-z0-9_])clock\\("
    "(^|[^A-Za-z0-9_])clock_gettime\\("
    "(^|[^A-Za-z0-9_])gettimeofday\\("
    "GetTickCount")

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

# Generated corpus text and the hand-written replay cases quote real
# history as inert string literals: the tokens they carry are data, not
# API calls.
set(data_only "test_edit_replay_data.c;test_edit_replay_spikes.c")

# QPC declarations/uses inside vendored harness headers and the sanctioned
# timing seam; benchmark/probe tools are not ctest entries.
set(clock_owner_paths "utest.h" "ubench.h" "test_timing.h")

set(offenders "")
foreach(f ${TEST_FILES})
  file(RELATIVE_PATH rel "${tests_dir}" "${f}")
  get_filename_component(f_name "${rel}" NAME)
  if (f_name IN_LIST data_only)
    continue()
  endif()
  file(READ "${f}" content)
  foreach(pat ${forbidden})
    if (content MATCHES "${pat}")
      list(APPEND offenders "  ${rel}: ${pat}")
    endif()
  endforeach()

  if (rel IN_LIST clock_owner_paths)
    continue()
  endif()
  if (f_name MATCHES "^(bench_|probe_)")
    continue()
  endif()
  foreach(pat ${clock_forbidden})
    if (content MATCHES "${pat}")
      list(APPEND offenders "  ${rel}: ${pat}")
    endif()
  endforeach()
endforeach()
foreach(f ${TEST_SWIFT})
  file(RELATIVE_PATH rel "${tests_dir}" "${f}")
  file(READ "${f}" content)
  foreach(pat ${swift_forbidden})
    if (content MATCHES "${pat}")
      list(APPEND offenders "  ${rel}: ${pat}")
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
