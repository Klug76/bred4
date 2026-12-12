# Filesystem-access policy for the macOS platform layer.
#
# The mac layer reaches user media only through the modules that own that
# policy: DocLoader reads a file the user asked for, MacSession writes the
# current document, AppController owns the open/save panels, and MruStore
# keeps app state in Application Support. A new direct FS call anywhere
# else fails the build, mirroring check_fs_policy.cmake on the Win32 side.
# Owners are matched by relative path: moving an owner into a subdirectory
# must not widen the exemption.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P check_fs_policy_mac.cmake

# Script mode has no policy version of its own; without this IN_LIST
# (CMP0057) is not an operator on CMake < 3.31.
cmake_minimum_required(VERSION 3.28)

if(NOT BRED4_SOURCE_DIR)
  message(FATAL_ERROR "BRED4_SOURCE_DIR is not set")
endif()

set(mac_dir "${BRED4_SOURCE_DIR}/src/platform/mac")
file(GLOB_RECURSE mac_sources "${mac_dir}/*.swift")
if (NOT mac_sources)
  message(FATAL_ERROR "fs policy: no Swift sources found under src/platform/mac")
endif()

set(read_owner  "io/DocLoader.swift")
set(write_owners "app/MacSession.swift" "io/FileWriter.swift")
set(panel_owner "app/AppController.swift")
# RecoveryStore touches only the recovery directory; it is the session
# snapshot owner, not a user-document reader.
set(state_owners "app/MruStore.swift" "app/SettingsStore.swift"
                 "io/RecoveryStore.swift")
set(stat_owners "io/FileState.swift" "io/FileWriter.swift")

set(read_tokens  "Data(contentsOf:" "String(contentsOf" "FileHandle("
                 "FileManager." "stat(" "Darwin.open(" "realpath(")
set(write_tokens ".write(to:" "FileManager." "mkstemp(" "fchmod("
                 "rename(" "unlink(" "Darwin.unlink(" "fsync("
                 "listxattr(" "getxattr(" "setxattr(")
set(panel_tokens "NSOpenPanel" "NSSavePanel")

foreach(src IN LISTS mac_sources)
  file(RELATIVE_PATH rel "${mac_dir}" "${src}")
  file(READ "${src}" text)

  foreach(tok IN LISTS read_tokens)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1
       AND NOT rel STREQUAL read_owner
       AND NOT rel IN_LIST stat_owners
       AND NOT rel IN_LIST state_owners)
      message(FATAL_ERROR
        "${rel}: direct filesystem read '${tok}' is outside the policy "
        "(allowed: ${read_owner}, ${stat_owners}, ${state_owners})")
    endif()
  endforeach()

  foreach(tok IN LISTS write_tokens)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1
       AND NOT rel IN_LIST write_owners
       AND NOT rel IN_LIST state_owners)
      message(FATAL_ERROR
        "${rel}: direct filesystem write '${tok}' is outside the policy "
        "(allowed: ${write_owners}, ${state_owners})")
    endif()
  endforeach()

  foreach(tok IN LISTS panel_tokens)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1 AND NOT rel STREQUAL panel_owner)
      message(FATAL_ERROR
        "${rel}: '${tok}' must live in ${panel_owner}")
    endif()
  endforeach()
endforeach()

message(STATUS "mac fs policy check: OK (${mac_sources})")
