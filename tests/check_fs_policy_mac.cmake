# Filesystem-access policy for the macOS platform layer.
#
# The mac layer reaches user media only through the modules that own that
# policy: DocLoader reads a file the user asked for, MacSession writes the
# current document, AppController owns the open/save panels, and MruStore
# keeps app state in Application Support. A new direct FS call anywhere
# else fails the build, mirroring check_fs_policy.cmake on the Win32 side.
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

set(read_owner  "DocLoader.swift")
set(write_owners "MacSession.swift" "FileWriter.swift")
set(panel_owner "AppController.swift")
# RecoveryStore touches only the recovery directory; it is the session
# snapshot owner, not a user-document reader.
set(state_owners "MruStore.swift" "SettingsStore.swift" "RecoveryStore.swift")
set(stat_owners "FileState.swift" "FileWriter.swift")

set(read_tokens  "Data(contentsOf:" "String(contentsOf" "FileHandle("
                 "FileManager." "stat(")
set(write_tokens ".write(to:" "FileManager." "mkstemp(" "fchmod("
                 "rename(" "unlink(" "fsync(" "listxattr(" "getxattr("
                 "setxattr(")
set(panel_tokens "NSOpenPanel" "NSSavePanel")

foreach(src IN LISTS mac_sources)
  get_filename_component(name "${src}" NAME)
  file(READ "${src}" text)

  foreach(tok IN LISTS read_tokens)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1
       AND NOT name STREQUAL read_owner
       AND NOT name IN_LIST stat_owners
       AND NOT name IN_LIST state_owners)
      message(FATAL_ERROR
        "${name}: direct filesystem read '${tok}' is outside the policy "
        "(allowed: ${read_owner}, ${stat_owners}, ${state_owners})")
    endif()
  endforeach()

  foreach(tok IN LISTS write_tokens)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1
       AND NOT name IN_LIST write_owners
       AND NOT name IN_LIST state_owners)
      message(FATAL_ERROR
        "${name}: direct filesystem write '${tok}' is outside the policy "
        "(allowed: ${write_owners}, ${state_owners})")
    endif()
  endforeach()

  foreach(tok IN LISTS panel_tokens)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1 AND NOT name STREQUAL panel_owner)
      message(FATAL_ERROR
        "${name}: '${tok}' must live in ${panel_owner}")
    endif()
  endforeach()
endforeach()
