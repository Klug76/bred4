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

set(fs_owner_paths
    win_file_io.c win_recovery.c win_recovery_spawn.c win_state_file.c win_log.c
    win_dlg_open.c win_dlg_save.c
    # PNG diagnostics render into a caller-supplied path (test-only define).
    d2d_com/win_d2d_wrap.cpp)

set(canonical_owner_paths
    win_file_io.c win_main.c win_recovery.c win_session.c)

set(fs_api_calls
    "CreateFileW(" "CreateFile2(" "CopyFile2("
    "ReadFile(" "WriteFile(" "FlushFileBuffers("
    "GetFileSize(" "GetFileSizeEx(" "GetFileTime(" "SetFileTime("
    "SetFilePointer(" "SetEndOfFile("
    "DeleteFileW(" "CopyFileW(" "CopyFileExW("
    "MoveFileW(" "MoveFileWithProgressW(" "MoveFileExW("
    "ReplaceFileW(" "FindFirstFileW(" "FindFirstFileExW("
    "FindNextFileW(" "FindClose("
    "GetFileAttributesW(" "GetFileAttributesExW(" "SetFileAttributesW("
    "CreateDirectoryW(" "RemoveDirectoryW(" "_wmkdir(" "_wrmdir("
    "GetFullPathNameW(" "GetShortPathNameW("
    "GetFinalPathNameByHandleW(" "GetDriveTypeW("
    "GetCurrentDirectoryW(" "SetCurrentDirectoryW("
    "GetTempPathW(" "GetTempPath2W(" "GetTempFileNameW("
    "SHGetFolderPathW(" "CreateProcessW("
    "GetOpenFileNameW(" "GetSaveFileNameW("
    "_wfsopen(" "_wfopen(" "_wfreopen(" "_wopen("
    "_wremove(" "_wrename(" "_wstat(" "_wstat64("
    "GetModuleFileNameW(")

foreach(src IN LISTS platform_sources)
  file(RELATIVE_PATH rel "${platform_dir}" "${src}")
  file(READ "${src}" text)

  if(NOT rel IN_LIST fs_owner_paths)
    foreach(api IN LISTS fs_api_calls)
      string(FIND "${text}" "${api}" pos)
      if(pos EQUAL -1)
        continue()
      endif()
      message(FATAL_ERROR
        "${rel}: direct filesystem call '${api}' is outside the fs policy")
    endforeach()
  endif()

  string(FIND "${text}" "win_path_canonical" pos)
  if(NOT pos EQUAL -1 AND NOT rel IN_LIST canonical_owner_paths)
    message(FATAL_ERROR
      "${rel}: win_path_canonical is restricted to "
      "win_file_io.c/win_main.c/win_recovery.c/win_session.c")
  endif()
endforeach()

file(GLOB_RECURSE all_sources
     "${BRED4_SOURCE_DIR}/src/*.c"
     "${BRED4_SOURCE_DIR}/src/*.cpp")

foreach(forbidden
        SHGetFileInfoW GetVolumeInformationW GetLogicalDrives
        GetLongPathNameW SHAddToRecentDocs)
  foreach(src IN LISTS all_sources)
    file(READ "${src}" text)
    string(FIND "${text}" "${forbidden}" pos)
    if(NOT pos EQUAL -1)
      message(FATAL_ERROR
        "${src}: '${forbidden}' is forbidden by the filesystem policy")
    endif()
  endforeach()
endforeach()

message(STATUS "win fs policy check: OK (${platform_sources})")
