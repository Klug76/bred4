# The TTY binary must not carry an embedded RPATH/RUNPATH (elevated save
# executes the binary as root; a library search path into a writable
# directory would be a privilege escalation).
if(NOT BRED4_BINARY)
  message(FATAL_ERROR "BRED4_BINARY is not set")
endif()

find_program(BRED4_READELF readelf)
find_program(BRED4_OTOOL otool)

if(BRED4_READELF)
  execute_process(COMMAND "${BRED4_READELF}" -d "${BRED4_BINARY}"
                  RESULT_VARIABLE rc
                  OUTPUT_VARIABLE out
                  ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "readelf failed: ${err}")
  endif()
  if(out MATCHES "\\((RPATH|RUNPATH)\\)")
    message(FATAL_ERROR "br4 has an RPATH/RUNPATH entry")
  endif()
elseif(BRED4_OTOOL)
  execute_process(COMMAND "${BRED4_OTOOL}" -l "${BRED4_BINARY}"
                  RESULT_VARIABLE rc
                  OUTPUT_VARIABLE out
                  ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "otool failed: ${err}")
  endif()
  if(out MATCHES "LC_RPATH")
    message(FATAL_ERROR "br4 has an LC_RPATH load command")
  endif()
else()
  message(FATAL_ERROR "neither readelf nor otool is available")
endif()

message(STATUS "tty rpath policy check: OK")
