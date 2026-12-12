# Print GDI backend policy (Win7).
#
# The Win7 print modules must keep loading on a clean Windows 7 and must
# not use the stock DC brush/pen objects:
#
# - A stock DC brush resolves its color late on printer drivers: the
#   print probe saw every fill of a page come out in the last color set.
#   The bug does not reproduce on a memory DC, so the source is the only
#   place that can catch it.
# - Any Direct2D or WinRT dependency (headers, combase, RoInitialize)
#   makes the backend unusable on Windows 7, where combase does not
#   exist.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P check_print_gdi_policy.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT BRED4_SOURCE_DIR)
  message(FATAL_ERROR "BRED4_SOURCE_DIR is not set")
endif()

# win_gdi_*: canvas and page painter; win_print_gdi*: session, job and
# window. The WinRT frontend (win_print.cpp) and the dispatcher
# (win_print.c) are not part of the backend and are not scanned.
set(win32_dir "${BRED4_SOURCE_DIR}/src/platform/win32")
file(GLOB_RECURSE backend_sources
     "${win32_dir}/win_gdi_*.c"
     "${win32_dir}/win_gdi_*.h"
     "${win32_dir}/win_print_gdi*.c"
     "${win32_dir}/win_print_gdi*.h")

if(NOT backend_sources)
  message(FATAL_ERROR
          "print GDI policy check: no backend sources found under "
          "${win32_dir} (win_gdi_*.c, win_print_gdi*.c)")
endif()

set(forbidden
    dc_brush
    setdcbrushcolor
    dc_pen
    setdcpencolor
    d2d1
    windows.ui
    roinitialize
    combase)

set(offenders "")
foreach(src IN LISTS backend_sources)
  file(READ "${src}" text)
  string(TOLOWER "${text}" lower)
  foreach(token IN LISTS forbidden)
    string(FIND "${lower}" "${token}" pos)
    if(NOT pos EQUAL -1)
      list(APPEND offenders "  ${src}: ${token}")
    endif()
  endforeach()
endforeach()

if(offenders)
  string(REPLACE ";" "\n" offenders_text "${offenders}")
  message(FATAL_ERROR
          "print GDI policy check FAILED (the Win7 print backend must "
          "stay GDI-only):\n${offenders_text}")
endif()

message(STATUS "print GDI policy check: OK (${backend_sources})")
