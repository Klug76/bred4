# Filesystem-access policy for the Win32 platform layer.
#
# Allowed to touch user media: the current document, the file the user
# explicitly opens/saves, and app-state files (settings/recovery/log).
# Everything else must be compared as stored strings, never canonicalized
# or stat'ed. This script fails the build if a new direct FS call appears
# outside the modules that own that policy, or if the expensive canonical
# comparison leaks into a hot path.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P check_fs_policy.cmake

if(NOT BRED4_SOURCE_DIR)
  message(FATAL_ERROR "BRED4_SOURCE_DIR is not set")
endif()

set(platform_dir "${BRED4_SOURCE_DIR}/src/platform/win32")
# The platform layer has subdirectories (render/, d2d_com/): recurse so a
# new module cannot dodge the policy by moving down a level.
file(GLOB_RECURSE platform_sources
     "${platform_dir}/*.c"
     "${platform_dir}/*.cpp")

set(fs_owner_files
    win_file_io.c win_recovery.c win_mru.c win_log.c
    win_dlg_open.c win_dlg_save.c
    # PNG diagnostics render into a caller-supplied path (test-only define).
    win_d2d_wrap.cpp)

set(fs_api_calls
    "CreateFileW(" "ReadFile(" "WriteFile(" "FlushFileBuffers("
    "GetFileSizeEx(" "GetFileTime(" "SetFileTime(" "DeleteFileW("
    "MoveFileExW(" "ReplaceFileW(" "FindFirstFileW(" "FindNextFileW(" "FindClose("
    "GetFileAttributesW(" "CreateDirectoryW(" "GetFullPathNameW("
    "GetFinalPathNameByHandleW(" "GetDriveTypeW("
    "SHGetFolderPathW(" "CreateProcessW(" "SetFilePointerEx("
    "GetOpenFileNameW(" "GetSaveFileNameW("
    "_wfsopen(" "_wremove(" "_wrename(" "GetModuleFileNameW(")

foreach(src IN LISTS platform_sources)
  get_filename_component(name "${src}" NAME)
  file(READ "${src}" text)

  if(NOT name IN_LIST fs_owner_files)
    foreach(api IN LISTS fs_api_calls)
      string(FIND "${text}" "${api}" pos)
      if(pos EQUAL -1)
        continue()
      endif()
      # The Debug menu still scans assets at startup; it is removed later.
      if((name STREQUAL "win_main.c" OR name STREQUAL "win_main_menu.c")
         AND (api STREQUAL "FindFirstFileW("
              OR api STREQUAL "FindNextFileW("
              OR api STREQUAL "FindClose("))
        continue()
      endif()
      message(FATAL_ERROR
        "${name}: direct filesystem call '${api}' is outside the fs policy")
    endforeach()
  endif()

  string(FIND "${text}" "win_path_equal_canonical" pos)
  if(NOT pos EQUAL -1 AND NOT name STREQUAL "win_file_io.c")
    message(FATAL_ERROR
      "${name}: win_path_equal_canonical opens both paths; compare stored strings instead")
  endif()

  string(FIND "${text}" "win_path_canonical" pos)
  if(NOT pos EQUAL -1
     AND NOT name STREQUAL "win_file_io.c"
     AND NOT name STREQUAL "win_main.c"
     AND NOT name STREQUAL "win_recovery.c"
     AND NOT name STREQUAL "win_session.c")
    message(FATAL_ERROR
      "${name}: win_path_canonical is restricted to "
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
