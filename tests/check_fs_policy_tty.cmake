# Filesystem-access policy for the TTY platform layer.
#
# The TTY layer reaches the filesystem only through the module that owns
# that policy: tty_file_io.c reads documents and writes saves/stats
# snapshots. A new direct FS call anywhere else in src/platform/tty
# fails the build, mirroring check_fs_policy.cmake on the Win32 side.
# Owners are matched by relative path.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P check_fs_policy_tty.cmake

if(NOT BRED4_SOURCE_DIR)
  message(FATAL_ERROR "BRED4_SOURCE_DIR is not set")
endif()

set(tty_dir "${BRED4_SOURCE_DIR}/src/platform/tty")
file(GLOB_RECURSE tty_sources "${tty_dir}/*.c")
if (NOT tty_sources)
  message(FATAL_ERROR "fs policy: no C sources found under src/platform/tty")
endif()

set(read_owner  "tty_file_io.c")

# open-class tokens: every call that names a path. fd-level read/write
# (terminal I/O in tty_term.c, save streams) is free — the fd itself can
# only come from a policy-guarded open.
set(fs_tokens
    "fopen(" "open(" "openat(" "freopen(" "rename(" "renameat("
    "unlink(" "remove(" "mkdir(" "mkdtemp(" "mkstemp(" "stat("
    "lstat(" "fstatat(" "access(" "opendir(" "readdir(" "closedir("
    "truncate(" "tmpfile(" "pathconf(" "realpath(" "readlink(")

foreach(src IN LISTS tty_sources)
  file(RELATIVE_PATH rel "${tty_dir}" "${src}")
  file(READ "${src}" text)
  foreach(tok IN LISTS fs_tokens)
    string(FIND "${text}" "${tok}" pos)
    if(NOT pos EQUAL -1 AND NOT rel STREQUAL read_owner)
      message(FATAL_ERROR
        "${rel}: direct filesystem call '${tok}' is outside the policy "
        "(allowed: ${read_owner})")
    endif()
  endforeach()
endforeach()

message(STATUS "tty fs policy check: OK (${tty_sources})")
