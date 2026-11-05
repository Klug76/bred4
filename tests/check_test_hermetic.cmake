# check_test_hermetic.cmake — tests must not depend on the desktop focus,
# keyboard state or user settings. Invoked as:
#   cmake -DBRED4_SOURCE_DIR=<project root> -P <this script>

if (NOT DEFINED BRED4_SOURCE_DIR)
  message(FATAL_ERROR "test hermetic check: BRED4_SOURCE_DIR not provided")
endif()

file(GLOB TEST_FILES "${BRED4_SOURCE_DIR}/tests/*.c")
if (NOT TEST_FILES)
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
    "TaskDialog")

set(offenders "")
foreach(f ${TEST_FILES})
  file(READ "${f}" content)
  foreach(pat ${forbidden})
    if (content MATCHES "${pat}")
      list(APPEND offenders "  ${f}: ${pat}")
    endif()
  endforeach()
endforeach()

if (offenders)
  string(REPLACE ";" "\n" offenders_text "${offenders}")
  message(FATAL_ERROR
          "test hermetic check FAILED (use the win_edit/win_find test seams):\n"
          "${offenders_text}")
endif()

message(STATUS "test hermetic check: OK (${TEST_FILES})")
