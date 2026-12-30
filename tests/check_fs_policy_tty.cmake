# Filesystem-access policy for the TTY platform layer.
#
# The TTY layer reaches the filesystem only through the module that owns
# that policy: tty_file_io.c reads documents and writes saves/stats
# snapshots. A new direct FS call anywhere else in src/platform/tty
# fails the build, mirroring check_fs_policy.cmake on the Win32 side.
# Owners are matched by relative path.
#
# Calls are matched at an identifier boundary (spaces/tabs before "(" are
# allowed), so "link(" does not hit "unlink(" and "stat(" does not hide
# inside "fstatat(". fd-level read/write are free: the fd can only come
# from a policy-guarded open. fd metadata (fchmod/fchown/ftruncate/...)
# is FS access and is guarded like path calls.
#
# The tty_file_* wrapper API is guarded separately: a call site outside
# the listed owner callers fails even though no raw POSIX name appears.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P check_fs_policy_tty.cmake

cmake_minimum_required(VERSION 3.28)

if(NOT BRED4_SOURCE_DIR)
  message(FATAL_ERROR "BRED4_SOURCE_DIR is not set")
endif()

set(tty_dir "${BRED4_SOURCE_DIR}/src/platform/tty")
file(GLOB_RECURSE tty_sources "${tty_dir}/*.c")
if (NOT tty_sources)
  message(FATAL_ERROR "fs policy: no C sources found under src/platform/tty")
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

set(read_owner "tty_file_io.c")

set(fs_tokens
    "fopen(" "fopen64(" "freopen(" "freopen64(" "open(" "openat(" "openat2("
    "open64(" "openat64("
    "rename(" "renameat(" "renameat2(" "unlink(" "unlinkat(" "remove("
    "mkdir(" "mkdirat(" "mkdtemp(" "mkstemp(" "mkostemp(" "mkstemps("
    "mkostemps(" "mkfifo(" "mkfifoat(" "mknodat("
    "stat(" "stat64(" "lstat(" "lstat64(" "fstat(" "fstat64("
    "fstatat(" "fstatat64(" "access(" "faccessat("
    "opendir(" "readdir(" "readdir64(" "readdir_r(" "closedir("
    "truncate(" "truncate64(" "ftruncate(" "ftruncate64("
    "tmpfile(" "pathconf(" "realpath(" "readlink(" "readlinkat("
    "fchmod(" "fchmodat(" "fchown(" "fchownat("
    "futimens(" "futimes(" "futimesat(" "utimensat(" "utime(" "utimes("
    "lutimes(" "lchown(" "lchmod(" "chmod(" "chown("
    "link(" "linkat(" "symlink(" "symlinkat("
    "statx(" "statfs(" "statvfs(" "creat(" "rmdir("
    "chdir(" "getcwd(" "fsync(" "flock("
    "flistxattr(" "fgetxattr(" "fsetxattr(" "fremovexattr(")

set(tty_wrappers
    tty_file_read_bytes tty_file_write_atomic tty_file_write_atomic_ex
    tty_file_write_atomic_reason tty_file_find_helper
    tty_file_write_direct
    tty_file_temp_write tty_file_temp_cleanup tty_file_stat_ex
    tty_file_canonical tty_file_is_dir tty_file_list_dir
    tty_file_config_dir tty_file_make_dir
    tty_file_lock_acquire tty_file_lock_acquire_timeout
    tty_file_lock_try_acquire tty_file_lock_release
    tty_file_expand_path
    tty_file_state_dir tty_file_make_dirs tty_file_write_atomic_private
    tty_file_read_limited tty_file_read_prefix tty_file_remove
    tty_file_move tty_file_lock_path
    tty_file_ident_equal tty_file_elev_preflight tty_file_elev_check_path
    tty_file_elev_open_target tty_file_elev_guard_target
    tty_file_elev_revalidate tty_file_elev_write
    tty_file_elev_copy_xattrs
    tty_file_elev_readback tty_file_elev_socket_create
    tty_file_elev_socket_chmod tty_file_elev_socket_verify
    tty_file_elev_socket_cleanup
    tty_file_open_tty tty_file_tty_available tty_file_self_exe
    tty_file_self_exe_trusted tty_file_exec_path_trusted
    tty_file_validate_sudo)

set(wrap_tty_file_read_bytes      "tty_file_io.c;tty_cli.c;tty_session.c")
set(wrap_tty_file_write_atomic    "tty_file_io.c;tty_session.c;tty_print.c")
set(wrap_tty_file_write_atomic_ex "tty_file_io.c;tty_print.c")
set(wrap_tty_file_write_atomic_reason "tty_file_io.c;tty_session.c")
set(wrap_tty_file_find_helper     "tty_file_io.c;tty_clip_exec.c;tty_print_exec.c")
set(wrap_tty_file_write_direct    "tty_file_io.c")
set(wrap_tty_file_temp_write      "tty_file_io.c;tty_print.c")
set(wrap_tty_file_temp_cleanup    "tty_file_io.c;tty_print.c")
set(wrap_tty_file_stat_ex         "tty_file_io.c;tty_prompt.c;tty_session.c;tty_recovery.c")
set(wrap_tty_file_canonical       "tty_file_io.c;tty_session.c;tty_prompt.c;tty_recovery.c")
set(wrap_tty_file_is_dir          "tty_file_io.c;tty_prompt.c")
set(wrap_tty_file_list_dir        "tty_file_io.c;tty_prompt.c;tty_recovery.c")
set(wrap_tty_file_config_dir      "tty_file_io.c;tty_session.c")
set(wrap_tty_file_make_dir        "tty_file_io.c;tty_session.c")
set(wrap_tty_file_lock_acquire    "tty_file_io.c;tty_session.c")
set(wrap_tty_file_lock_acquire_timeout "tty_file_io.c;tty_session.c")
set(wrap_tty_file_lock_try_acquire "tty_file_io.c")
set(wrap_tty_file_lock_release    "tty_file_io.c;tty_session.c;tty_recovery.c")
set(wrap_tty_file_expand_path     "tty_file_io.c;tty_path_hist.c;tty_prompt.c")
set(wrap_tty_file_state_dir       "tty_file_io.c;tty_recovery.c")
set(wrap_tty_file_make_dirs       "tty_file_io.c;tty_recovery.c")
set(wrap_tty_file_write_atomic_private "tty_file_io.c;tty_recovery.c")
set(wrap_tty_file_read_limited    "tty_file_io.c;tty_recovery.c")
set(wrap_tty_file_read_prefix     "tty_file_io.c;tty_recovery.c")
set(wrap_tty_file_remove          "tty_file_io.c;tty_recovery.c")
set(wrap_tty_file_move            "tty_file_io.c;tty_recovery.c")
set(wrap_tty_file_lock_path       "tty_file_io.c;tty_recovery.c")
set(wrap_tty_file_ident_equal     "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_preflight  "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_check_path "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_open_target "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_guard_target "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_revalidate "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_write      "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_copy_xattrs "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_readback   "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_socket_create "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_socket_chmod "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_socket_verify "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_elev_socket_cleanup "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_open_tty        "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_tty_available   "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_self_exe        "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_self_exe_trusted "tty_file_io.c;tty_elevate.c")
set(wrap_tty_file_exec_path_trusted "tty_file_io.c")
set(wrap_tty_file_validate_sudo   "tty_file_io.c;tty_elevate.c")

foreach(src IN LISTS tty_sources)
  file(RELATIVE_PATH rel "${tty_dir}" "${src}")
  file(READ "${src}" text)

  if(NOT rel STREQUAL read_owner)
    policy_calls_in("${text}" "${fs_tokens}" calls)
    if(calls)
      list(GET calls 0 first)
      message(FATAL_ERROR
        "${rel}: direct filesystem call '${first}(' is outside the policy "
        "(allowed: ${read_owner})")
    endif()
  endif()

  policy_calls_in("${text}" "${tty_wrappers}" calls)
  foreach(wrapper IN LISTS calls)
    set(allowed "${wrap_${wrapper}}")
    if(NOT rel IN_LIST allowed)
      message(FATAL_ERROR
        "${rel}: '${wrapper}(' is outside the fs policy "
        "(owner callers: ${allowed})")
    endif()
  endforeach()
endforeach()

message(STATUS "tty fs policy check: OK (${tty_sources})")
