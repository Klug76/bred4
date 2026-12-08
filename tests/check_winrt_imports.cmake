# WinRT import policy (Win7 loadability).
#
# The Win10+ print frontend resolves combase entry points at runtime
# (win_print.cpp), so the exe must carry no static WinRT or combase
# imports; otherwise it fails to load on Windows 7, where combase does
# not exist. The GDI policy check scans sources only, so this one looks
# at the linked image.
#
# Usage: cmake -DBRED4_EXE=<bred4.exe> -DDUMPBIN=<dumpbin.exe> \
#              -P check_winrt_imports.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT BRED4_EXE)
  message(FATAL_ERROR "BRED4_EXE is not set")
endif()
if(NOT DUMPBIN)
  message(FATAL_ERROR "DUMPBIN is not set")
endif()
if(NOT EXISTS "${BRED4_EXE}")
  message(FATAL_ERROR "print WinRT policy: exe not found: ${BRED4_EXE}")
endif()
if(NOT EXISTS "${DUMPBIN}")
  message(FATAL_ERROR "print WinRT policy: dumpbin not found: ${DUMPBIN}")
endif()

execute_process(COMMAND "${DUMPBIN}" /nologo /imports "${BRED4_EXE}"
                OUTPUT_VARIABLE imports
                ERROR_VARIABLE dumpbin_err
                RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR
          "print WinRT policy: dumpbin failed (${rc}): ${dumpbin_err}")
endif()

set(forbidden
    api-ms-win-core-winrt
    combase.dll)

string(TOLOWER "${imports}" lower)
set(offenders "")
foreach(token IN LISTS forbidden)
  string(FIND "${lower}" "${token}" pos)
  if(NOT pos EQUAL -1)
    list(APPEND offenders "  ${token}")
  endif()
endforeach()

if(offenders)
  string(REPLACE ";" "\n" offenders_text "${offenders}")
  message(FATAL_ERROR
          "print WinRT policy FAILED (${BRED4_EXE}): static imports found, "
          "the exe must keep loading on Windows 7:\n${offenders_text}")
endif()

message(STATUS "print WinRT policy: OK (${BRED4_EXE})")
