# Filesystem-access policy for the Win32 platform layer.
#
# Allowed to touch user media: the current document, the file the user
# explicitly opens/saves, and app-state files (settings/recovery/log).
# Everything else must be compared as stored strings, never canonicalized
# or stat'ed. This script fails the build if a new direct FS call appears
# outside the modules that own that policy, or if the expensive canonical
# comparison leaks into a hot path. Owners are matched by relative path:
# moving an owner into a subdirectory must not widen the exemption.
#
# Calls are matched at an identifier boundary, so "_open(" does not hit
# "win_find_open(" and "_stat(" does not hide inside "win_file_stat(";
# spaces/tabs before "(" are allowed. Comments and string literals still
# count as occurrences. Only *.c/*.cpp are scanned (not headers).
#
# The platform wrapper API (win_file_stat, win_file_read_bytes, ...) is
# guarded separately: a call site outside the listed owner callers fails
# even though no raw Win32 API name appears there.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P check_fs_policy.cmake

# Script mode has no policy version of its own; without this IN_LIST
# (CMP0057) is not an operator on CMake < 3.31.
cmake_minimum_required(VERSION 3.28)

if(NOT BRED4_SOURCE_DIR)
  message(FATAL_ERROR "BRED4_SOURCE_DIR is not set")
endif()

set(platform_dir "${BRED4_SOURCE_DIR}/src/platform/win32")
# The platform layer has subdirectories (render/, d2d_com/): recurse so a
# new module cannot dodge the policy by moving down a level.
file(GLOB_RECURSE platform_sources
     "${platform_dir}/*.c"
     "${platform_dir}/*.cpp")
if (NOT platform_sources)
  message(FATAL_ERROR
    "fs policy: no Win32 sources found under src/platform/win32")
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

set(fs_owner_paths
    win_file_io.c win_recovery.c win_recovery_spawn.c win_state_file.c win_log.c
    win_dlg_open.c win_dlg_save.c win_dlg_system.cpp
    # Drop children are started from the module path (GetModuleFileNameW);
    # document access stays on the wrappers.
    win_main_drop.c
    # Elevated save owns its pipe, launch and target verification.
    win_elevate.c
    # The updater owns its .new/.old replacement of the program file.
    win_update.c
    # PNG diagnostics render into a caller-supplied path (test-only define).
    d2d_com/win_d2d_wrap.cpp)

set(canonical_owner_paths
    win_file_io.c win_main.c win_main_drop.c win_recovery.c win_session.c)

set(fs_api_calls
    "CreateFileW(" "CreateFileA(" "CreateFile2("
    "CopyFile2(" "CopyFileW(" "CopyFileA(" "CopyFileExW(" "CopyFileExA("
    "MoveFileW(" "MoveFileA(" "MoveFileExW(" "MoveFileExA("
    "MoveFileWithProgressW(" "MoveFileWithProgressA("
    "ReplaceFileW(" "ReplaceFileA("
    "ReadFile(" "WriteFile(" "FlushFileBuffers("
    "GetFileSize(" "GetFileSizeEx(" "GetFileTime(" "SetFileTime("
    "SetFilePointer(" "SetEndOfFile("
    "DeleteFileW(" "DeleteFileA("
    "FindFirstFileW(" "FindFirstFileA(" "FindFirstFileExW(" "FindFirstFileExA("
    "FindNextFileW(" "FindNextFileA(" "FindClose("
    "GetFileAttributesW(" "GetFileAttributesA("
    "GetFileAttributesExW(" "GetFileAttributesExA("
    "SetFileAttributesW(" "SetFileAttributesA("
    "CreateDirectoryW(" "CreateDirectoryA("
    "RemoveDirectoryW(" "RemoveDirectoryA("
    "_wmkdir(" "_mkdir(" "_wrmdir(" "_rmdir("
    "GetFullPathNameW(" "GetFullPathNameA("
    "GetShortPathNameW(" "GetShortPathNameA("
    "GetFinalPathNameByHandleW(" "GetFinalPathNameByHandleA("
    "GetDriveTypeW(" "GetDriveTypeA("
    "GetCurrentDirectoryW(" "GetCurrentDirectoryA("
    "SetCurrentDirectoryW(" "SetCurrentDirectoryA("
    "GetTempPathW(" "GetTempPathA(" "GetTempPath2W(" "GetTempPath2A("
    "GetTempFileNameW(" "GetTempFileNameA("
    "SHGetKnownFolderPath(" "ShellExecuteW(" "ShellExecuteExW("
    "SHGetFolderPathW(" "SHGetFolderPathA("
    "SHCreateItemFromParsingName("
    "GetFileInformationByHandle("
    "CreateProcessW(" "CreateProcessA("
    "GetOpenFileNameW(" "GetOpenFileNameA("
    "GetSaveFileNameW(" "GetSaveFileNameA("
    "GetModuleFileNameW(" "GetModuleFileNameA("
    "_wfsopen(" "_fsopen(" "_wfopen(" "_wfreopen("
    "fopen(" "freopen(" "fopen_s(" "freopen_s("
    "_wfopen_s(" "_wfreopen_s("
    "_wopen(" "_open(" "_sopen(" "_sopen_s(" "_wsopen(" "_wsopen_s("
    "creat(" "_wcreat("
    "_wremove(" "_remove(" "_wrename(" "_rename("
    "_wstat(" "_stat(" "_wstat64(" "_stat64("
    "_wstat64i32(" "_stat64i32(" "_wstat32(" "_stat32("
    "_wstat32i64(" "_stat32i64(" "_wstati64(" "_stati64("
    "_wfindfirst(" "_findfirst(" "_wfindfirst64(" "_findfirst64("
    "_wfindfirsti64(" "_findfirsti64(" "_wfindfirst32(" "_findfirst32("
    "_wfindfirst32i64(" "_findfirst32i64("
    "_wfindfirst64i32(" "_findfirst64i32("
    "_wfindnext(" "_findnext(" "_wfindnext64(" "_findnext64("
    "_wfindnexti64(" "_findnexti64(" "_wfindnext32(" "_findnext32("
    "_wfindnext32i64(" "_findnext32i64("
    "_wfindnext64i32(" "_findnext64i32("
    "_waccess(" "_access(" "_waccess_s(" "_access_s("
    "_wchmod(" "_chmod(" "_wunlink(" "_unlink("
    "_wgetcwd(" "_getcwd(" "_wchdir(" "_chdir("
    "_wfullpath(" "_fullpath(" "_wmktemp(" "_mktemp("
    "_wmktemp_s(" "_mktemp_s(" "_wtmpnam(" "_tmpnam("
    "_wtmpnam_s(" "_tmpnam_s(" "tmpfile(" "tmpfile_s("
    "tmpnam(" "tempnam(" "remove(" "rename("
    "_utime(" "_utime32(" "_utime64(" "_futime(" "_futime32(" "_futime64("
    "_wutime(" "_wutime32(" "_wutime64(")

set(win_wrappers
    win_file_read_bytes win_file_read_bytes_capped
    win_file_write_atomic
    win_file_temp_reserve win_file_temp_commit win_file_temp_discard
    win_file_write_bytes_direct win_file_write_parts_direct
    win_file_stat win_file_stat_ex win_file_dir_ensure
    win_file_identity_get win_file_identity_equal win_file_write_verified
    win_open_url)

set(wrap_win_file_read_bytes       "win_file_io.c;win_main.c")
set(wrap_win_file_read_bytes_capped "win_file_io.c;win_session.c")
set(wrap_win_file_write_atomic     "win_file_io.c;win_main_save.c;win_print.cpp")
set(wrap_win_file_temp_reserve     "win_file_io.c;win_print_gdi.c")
set(wrap_win_file_temp_commit      "win_file_io.c;win_print_gdi.c")
set(wrap_win_file_temp_discard     "win_file_io.c;win_print_gdi.c")
set(wrap_win_file_write_bytes_direct "win_file_io.c;win_state_file.c")
set(wrap_win_file_write_parts_direct "win_file_io.c;win_recovery.c")
set(wrap_win_file_stat             "win_file_io.c;win_main.c;win_main_drop.c;win_main_mru.c;win_print_gdi.c;win_session.c")
set(wrap_win_file_stat_ex          "win_file_io.c;win_main_save.c;win_session.c")
set(wrap_win_file_dir_ensure       "win_file_io.c;win_state_file.c;win_recovery.c;win_log.c")
set(wrap_win_file_identity_get     "win_file_io.c;win_elevate.c")
set(wrap_win_file_identity_equal   "win_file_io.c;win_elevate.c")
set(wrap_win_file_write_verified   "win_file_io.c;win_elevate.c")
set(wrap_win_open_url              "win_file_io.c;win_update.c")

foreach(src IN LISTS platform_sources)
  file(RELATIVE_PATH rel "${platform_dir}" "${src}")
  file(READ "${src}" text)

  if(NOT rel IN_LIST fs_owner_paths)
    policy_calls_in("${text}" "${fs_api_calls}" calls)
    if(calls)
      list(GET calls 0 first)
      message(FATAL_ERROR
        "${rel}: direct filesystem call '${first}(' is outside the fs policy")
    endif()
  endif()

  policy_calls_in("${text}" "win_path_canonical(" canonical_calls)
  if(canonical_calls AND NOT rel IN_LIST canonical_owner_paths)
    message(FATAL_ERROR
      "${rel}: win_path_canonical is restricted to "
      "win_file_io.c/win_main.c/win_recovery.c/win_session.c")
  endif()

  policy_calls_in("${text}" "${win_wrappers}" calls)
  foreach(wrapper IN LISTS calls)
    set(allowed "${wrap_${wrapper}}")
    if(NOT rel IN_LIST allowed)
      message(FATAL_ERROR
        "${rel}: '${wrapper}(' is outside the fs policy "
        "(owner callers: ${allowed})")
    endif()
  endforeach()
endforeach()

file(GLOB_RECURSE all_sources
     "${BRED4_SOURCE_DIR}/src/*.c"
     "${BRED4_SOURCE_DIR}/src/*.cpp")

foreach(forbidden
        SHGetFileInfoW SHGetFileInfoA
        SHGetKnownFolderPath
        ShellExecuteW ShellExecuteExW
        GetVolumeInformationW GetVolumeInformationA
        GetLogicalDrives
        GetLongPathNameW GetLongPathNameA
        SHAddToRecentDocs)
  foreach(src IN LISTS all_sources)
    file(READ "${src}" text)
    string(FIND "${text}" "${forbidden}" pos)
    if(NOT pos EQUAL -1)
      if(forbidden STREQUAL "ShellExecuteExW"
         AND src MATCHES "platform/win32/win_elevate.c$")
        continue()
      endif()
      if(forbidden STREQUAL "ShellExecuteW"
         AND src MATCHES "platform/win32/win_file_io.c$")
        continue()
      endif()
      message(FATAL_ERROR
        "${src}: '${forbidden}' is forbidden by the filesystem policy")
    endif()
  endforeach()
endforeach()

message(STATUS "win fs policy check: OK (${platform_sources})")
