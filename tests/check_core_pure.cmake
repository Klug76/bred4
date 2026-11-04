# check_core_pure.cmake — src/core must never include windows.h.
# Invoked as: cmake -DBRED4_SOURCE_DIR=<project root> -P <this script>
# Registered as a ctest; fails listing every offending file.

if (NOT DEFINED BRED4_SOURCE_DIR)
  message(FATAL_ERROR "core purity check: BRED4_SOURCE_DIR not provided")
endif()

file(GLOB_RECURSE CORE_FILES
    "${BRED4_SOURCE_DIR}/src/core/*.c"
    "${BRED4_SOURCE_DIR}/src/core/*.h")

if (NOT CORE_FILES)
  message(FATAL_ERROR "core purity check: no files found under src/core")
endif()

set(offenders "")
foreach(f ${CORE_FILES})
  file(READ "${f}" content)
  string(TOLOWER "${content}" lower)
  if (lower MATCHES "windows\\.h|winbase\\.h|intrin\\.h")
    list(APPEND offenders "${f}")
  endif()
endforeach()

if (offenders)
  message(FATAL_ERROR "core purity check FAILED (Win32/intrinsic header in):\n  ${offenders}")
endif()

message(STATUS "core purity check: OK (${CORE_FILES})")
