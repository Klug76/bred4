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
# Calls are matched at an identifier boundary (spaces/tabs before "(" are
# allowed); plain API prefixes (FileManager., Data(contentsOf:, panels)
# are matched as literal substrings. Unqualified POSIX open/openat with
# O_* flags is a separate rule because a bare "open(" would also match
# Swift methods such as MacSession.open(path:). remove( stays excluded for
# the same reason (MruStore.remove(path:)); Darwin.remove( is covered.
#
# The DocLoader/FileWriter/MacFileStat wrapper API is guarded separately:
# a call site outside the listed owner callers fails even though no raw
# POSIX name appears.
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

function(policy_calls_in text tokens out)
  set(names "")
  foreach(tok IN LISTS tokens)
    string(REPLACE "(" "" name "${tok}")
    string(REPLACE "." "\\." name "${name}")
    list(APPEND names "${name}")
  endforeach()
  string(REPLACE ";" "|" alt "${names}")
  string(REGEX MATCHALL "(^|[^A-Za-z0-9_])(${alt})[ \t]*\\(" hits "${text}")
  set(found "")
  foreach(h IN LISTS hits)
    string(REGEX REPLACE "^[^A-Za-z0-9_]+" "" name "${h}")
    string(REGEX REPLACE "[ \t]*\\($" "" name "${name}")
    list(APPEND found "${name}")
  endforeach()
  set(${out} "${found}" PARENT_SCOPE)
endfunction()

set(read_owner  "io/DocLoader.swift")
set(write_owners "app/MacSession.swift" "io/FileWriter.swift")
set(panel_owner "app/AppController.swift")
# RecoveryStore touches only the recovery directory; it is the session
# snapshot owner, not a user-document reader.
set(state_owners "app/MruStore.swift" "app/SettingsStore.swift"
                 "app/OpenFileRegistry.swift"
                 "io/RecoveryStore.swift")
set(stat_owners "io/FileState.swift" "io/FileWriter.swift")
# Every module that may name a path; used by the unqualified-open rule.
set(all_owners ${read_owner} ${write_owners} ${stat_owners} ${state_owners})

set(read_plains "Data(contentsOf:" "String(contentsOf" "FileManager.")
set(read_calls
    "FileHandle(" "stat(" "lstat(" "fstat(" "fstatat("
    "resourceValues("
    "access(" "faccessat(" "readlink(" "readlinkat("
    "opendir(" "readdir(" "readdir_r(" "closedir("
    "realpath(" "statfs(" "getattrlist("
    "getxattr(" "listxattr(" "fgetxattr(" "flistxattr("
    "Darwin.open(" "fopen(" "freopen(" "tmpfile(" "mktemp(")

set(write_plains ".write(to:" "FileManager.")
set(write_calls
    "mkstemp(" "mkostemp(" "mkstemps(" "mkostemps(" "mkdtemp("
    "fchmod(" "fchown(" "ftruncate(" "futimens(" "futimes("
    "utimensat(" "utime(" "utimes(" "lutimes("
    "lchown(" "lchmod(" "chmod(" "chown(" "truncate("
    "rename(" "unlink(" "unlinkat(" "renameat("
    "link(" "linkat(" "symlink(" "symlinkat("
    "mkdir(" "mkdirat(" "rmdir(" "creat(" "mkfifo("
    "setxattr(" "fsetxattr(" "removexattr(" "fremovexattr("
    "fsync(" "Darwin.unlink(" "Darwin.remove("
    "copyfile(" "clonefile(" "fclonefileat(" "renamex_np(" "exchangedata("
    "fopen(" "freopen(" "tmpfile(" "mktemp(")

set(panel_plains "NSOpenPanel" "NSSavePanel")

set(mac_wrappers
    MacFileStat.capture MacFileStat.isDirectory MacFileStat.sameFile
    DocLoader.load DocLoader.createEmpty
    FileWriter.write)

set(wrap_MacFileStat.capture
    "io/FileState.swift;io/DocLoader.swift;app/MacSession.swift;app/AppController.swift;io/StartupPathPolicy.swift")
set(wrap_MacFileStat.isDirectory
    "io/FileState.swift;io/DocLoader.swift;io/FileDropPolicy.swift")
set(wrap_MacFileStat.sameFile
    "app/MacSession.swift;io/FileDropPolicy.swift;app/OpenFileRegistry.swift")
set(wrap_DocLoader.load "io/DocLoader.swift;app/MacSession.swift")
set(wrap_DocLoader.createEmpty "io/DocLoader.swift;app/MacSession.swift")
set(wrap_FileWriter.write "io/FileWriter.swift;app/MacSession.swift")

foreach(src IN LISTS mac_sources)
  file(RELATIVE_PATH rel "${mac_dir}" "${src}")
  file(READ "${src}" text)

  foreach(tok IN LISTS read_plains)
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
  policy_calls_in("${text}" "${read_calls}" calls)
  foreach(tok IN LISTS calls)
    if(NOT rel STREQUAL read_owner
       AND NOT rel IN_LIST stat_owners
       AND NOT rel IN_LIST state_owners)
      message(FATAL_ERROR
        "${rel}: direct filesystem read '${tok}(' is outside the policy "
        "(allowed: ${read_owner}, ${stat_owners}, ${state_owners})")
    endif()
  endforeach()

  foreach(tok IN LISTS write_plains)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1
       AND NOT rel IN_LIST write_owners
       AND NOT rel IN_LIST state_owners)
      message(FATAL_ERROR
        "${rel}: direct filesystem write '${tok}' is outside the policy "
        "(allowed: ${write_owners}, ${state_owners})")
    endif()
  endforeach()
  policy_calls_in("${text}" "${write_calls}" calls)
  foreach(tok IN LISTS calls)
    if(NOT rel IN_LIST write_owners
       AND NOT rel IN_LIST state_owners)
      message(FATAL_ERROR
        "${rel}: direct filesystem write '${tok}(' is outside the policy "
        "(allowed: ${write_owners}, ${state_owners})")
    endif()
  endforeach()

  foreach(tok IN LISTS panel_plains)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1 AND NOT rel STREQUAL panel_owner)
      message(FATAL_ERROR
        "${rel}: '${tok}' must live in ${panel_owner}")
    endif()
  endforeach()

  string(REGEX MATCH "(^|[^A-Za-z0-9_.])open(at)?[ \t]*\\([^)]*O_[A-Z]"
         open_match "${text}")
  if(open_match AND NOT rel IN_LIST all_owners)
    message(FATAL_ERROR
      "${rel}: unqualified POSIX open is outside the policy "
      "(allowed: ${all_owners})")
  endif()

  policy_calls_in("${text}" "${mac_wrappers}" calls)
  foreach(wrapper IN LISTS calls)
    set(allowed "${wrap_${wrapper}}")
    if(NOT rel IN_LIST allowed)
      message(FATAL_ERROR
        "${rel}: '${wrapper}(' is outside the fs policy "
        "(owner callers: ${allowed})")
    endif()
  endforeach()
endforeach()

message(STATUS "mac fs policy check: OK (${mac_sources})")
