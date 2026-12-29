# check_policy_selftest.cmake — the policy scripts must fail on the rules
# they claim to enforce and pass on the sanctioned forms. Builds throwaway
# source trees under the build directory and runs every policy on them.
#
# Usage: cmake -DBRED4_SOURCE_DIR=<repo root> -P <this script>

cmake_minimum_required(VERSION 3.28)

if (NOT DEFINED BRED4_SOURCE_DIR)
  message(FATAL_ERROR "policy selftest: BRED4_SOURCE_DIR not provided")
endif()

set(tests_dir "${BRED4_SOURCE_DIR}/tests")
set(root "${CMAKE_CURRENT_BINARY_DIR}/policy_selftest")
file(REMOVE_RECURSE "${root}")

set(failures "")

function(case_file case_root rel content)
  set(path "${case_root}/${rel}")
  get_filename_component(dir "${path}" DIRECTORY)
  file(MAKE_DIRECTORY "${dir}")
  file(WRITE "${path}" "${content}")
endfunction()

# run_case(<name> <script> <case_root> <expect_ok> <message_substring>)
function(run_case name script case_root expect_ok match)
  execute_process(
    COMMAND ${CMAKE_COMMAND} "-DBRED4_SOURCE_DIR=${case_root}" -P "${script}"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
  set(text "${out}${err}")
  set(ok FALSE)
  if (expect_ok)
    if (rc EQUAL 0)
      set(ok TRUE)
    endif()
  else()
    if (NOT rc EQUAL 0 AND text MATCHES "${match}")
      set(ok TRUE)
    endif()
  endif()
  if (NOT ok)
    string(APPEND failures
      "  ${name}: rc=${rc}, expected ${expect_ok}, match '${match}'\n")
    set(failures "${failures}" PARENT_SCOPE)
  endif()
endfunction()

function(run_junit_case name xml expect_ok match)
  set(case_root "${root}/${name}")
  case_file("${case_root}" "junit.xml" "${xml}")
  execute_process(
    COMMAND ${CMAKE_COMMAND}
            "-DBRED4_CTEST_JUNIT=${case_root}/junit.xml"
            -P "${tests_dir}/check_ctest_skips.cmake"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
  set(text "${out}${err}")
  set(ok FALSE)
  if (expect_ok)
    if (rc EQUAL 0)
      set(ok TRUE)
    endif()
  else()
    if (NOT rc EQUAL 0 AND text MATCHES "${match}")
      set(ok TRUE)
    endif()
  endif()
  if (NOT ok)
    set(failures "${failures}  ${name}: rc=${rc}, match '${match}'\n"
        PARENT_SCOPE)
  endif()
endfunction()

# ── core purity ─────────────────────────────────────────────────────

set(cp "${root}/core_pure_good")
case_file("${cp}" "src/core/ok.h" "#pragma once\n")
case_file("${cp}" "src/core/main.c"
  [=[#include <stdint.h>
#include "core/ok.h"
int main(void) { return 0; }
]=])
case_file("${cp}" "src/core/lex/brd_lex_vm_blob.c"
  [=[#include <pthread.h>
]=])
run_case(core_pure_good "${tests_dir}/check_core_pure.cmake" "${cp}" TRUE "")

set(cp "${root}/core_pure_bad_system")
case_file("${cp}" "src/core/main.c" [=[#include <windows.h>
]=])
run_case(core_pure_bad_system "${tests_dir}/check_core_pure.cmake" "${cp}"
         FALSE "windows\\.h")

set(cp "${root}/core_pure_bad_pthread")
case_file("${cp}" "src/core/other.c" [=[#include <pthread.h>
]=])
run_case(core_pure_bad_pthread "${tests_dir}/check_core_pure.cmake" "${cp}"
         FALSE "pthread\\.h")

set(cp "${root}/core_pure_escape")
case_file("${cp}" "src/outside.h" "#pragma once\n")
case_file("${cp}" "src/core/main.c" [=[#include "../outside.h"
]=])
run_case(core_pure_escape "${tests_dir}/check_core_pure.cmake" "${cp}"
         FALSE "outside\\.h")

# ── core layers ─────────────────────────────────────────────────────

set(cl "${root}/core_layers_good")
case_file("${cl}" "src/core/foo.h" "#pragma once\n")
case_file("${cl}" "src/core/main.c" [=[#include "core/foo.h"
]=])
run_case(core_layers_good "${tests_dir}/check_core_layers.cmake" "${cl}" TRUE "")

set(cl "${root}/core_layers_bad")
case_file("${cl}" "src/core/main.c" [=[#include "core/nope.h"
]=])
run_case(core_layers_bad "${tests_dir}/check_core_layers.cmake" "${cl}"
         FALSE "does not resolve")

# ── test hermeticity ────────────────────────────────────────────────

set(th "${root}/hermetic_good")
case_file("${th}" "tests/good_test.c"
  [=[static double t(void) { return test_now_ms(); }
]=])
run_case(hermetic_good "${tests_dir}/check_test_hermetic.cmake" "${th}" TRUE "")

set(th "${root}/hermetic_bad")
case_file("${th}" "tests/bad_test.c"
  [=[void f(void) { QueryPerformanceCounter(0); Sleep(1); EmptyClipboard(); }
]=])
run_case(hermetic_bad "${tests_dir}/check_test_hermetic.cmake" "${th}"
         FALSE "bad_test\\.c")

set(th "${root}/hermetic_bench")
case_file("${th}" "tests/bench_tool.c"
  [=[void f(void) { QueryPerformanceCounter(0); }
]=])
run_case(hermetic_bench "${tests_dir}/check_test_hermetic.cmake" "${th}" TRUE "")

# ── filesystem policy (win) ─────────────────────────────────────────

set(fw "${root}/fs_win_owner")
case_file("${fw}" "src/platform/win32/win_file_io.c"
  [=[void f(void) { CopyFileW(0, 0, 0); }
]=])
run_case(fs_win_owner "${tests_dir}/check_fs_policy.cmake" "${fw}" TRUE "")

set(fw "${root}/fs_win_sub")
case_file("${fw}" "src/platform/win32/sub/evil.c"
  [=[void f(void) { CopyFileW(0, 0, 0); }
]=])
run_case(fs_win_sub "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "sub/evil\\.c")

set(fw "${root}/fs_win_moved_owner")
case_file("${fw}" "src/platform/win32/sub/win_file_io.c"
  [=[void f(void) { CopyFileW(0, 0, 0); }
]=])
run_case(fs_win_moved_owner "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "sub/win_file_io\\.c")

set(fw "${root}/fs_win_canonical_ok")
case_file("${fw}" "src/platform/win32/win_main.c"
  [=[void f(void) { win_path_canonical(0); }
]=])
run_case(fs_win_canonical_ok "${tests_dir}/check_fs_policy.cmake" "${fw}" TRUE "")

set(fw "${root}/fs_win_canonical_bad")
case_file("${fw}" "src/platform/win32/sub/win_session.c"
  [=[void f(void) { win_path_canonical(0); }
]=])
run_case(fs_win_canonical_bad "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "sub/win_session\\.c")

# ── document-swap policy ─────────────────────────────────────────────

set(ds "${root}/doc_swap_good")
case_file("${ds}" "src/platform/win32/win_main.c"
  [=[void f(void) { panes_detach_doc(); win_session_install_file(); }
void g(void) { panes_detach_doc(); win_session_install_new(); }
]=])
case_file("${ds}" "src/platform/win32/win_main_save.c" "void h(void) {}\n")
case_file("${ds}" "src/platform/win32/win_main_recovery.c" "void i(void) {}\n")
run_case(doc_swap_good "${tests_dir}/check_doc_swap_policy.cmake" "${ds}" TRUE "")

set(ds "${root}/doc_swap_missing")
case_file("${ds}" "src/platform/win32/win_main.c"
  [=[void f(void) { win_session_install_file(); }
]=])
case_file("${ds}" "src/platform/win32/win_main_save.c" "void h(void) {}\n")
case_file("${ds}" "src/platform/win32/win_main_recovery.c" "void i(void) {}\n")
run_case(doc_swap_missing "${tests_dir}/check_doc_swap_policy.cmake" "${ds}"
         FALSE "not preceded by panes_detach_doc")

set(ds "${root}/doc_swap_late")
case_file("${ds}" "src/platform/win32/win_main.c"
  [=[void f(void) { win_session_install_file(); panes_detach_doc(); }
]=])
case_file("${ds}" "src/platform/win32/win_main_save.c" "void h(void) {}\n")
case_file("${ds}" "src/platform/win32/win_main_recovery.c" "void i(void) {}\n")
run_case(doc_swap_late "${tests_dir}/check_doc_swap_policy.cmake" "${ds}"
         FALSE "not preceded by panes_detach_doc")

set(ds "${root}/doc_swap_second")
case_file("${ds}" "src/platform/win32/win_main.c"
  [=[void f(void) { panes_detach_doc(); win_session_install_file();
win_session_install_new(); }
]=])
case_file("${ds}" "src/platform/win32/win_main_save.c" "void h(void) {}\n")
case_file("${ds}" "src/platform/win32/win_main_recovery.c" "void i(void) {}\n")
run_case(doc_swap_second "${tests_dir}/check_doc_swap_policy.cmake" "${ds}"
         FALSE "not preceded by panes_detach_doc")

# ── filesystem policy (mac) ─────────────────────────────────────────

set(fm "${root}/fs_mac_owner")
case_file("${fm}" "src/platform/mac/io/FileWriter.swift"
  [=[func f() { try "".write(to: url, atomically: true, encoding: .utf8) }
]=])
run_case(fs_mac_owner "${tests_dir}/check_fs_policy_mac.cmake" "${fm}" TRUE "")

set(fm "${root}/fs_mac_moved")
case_file("${fm}" "src/platform/mac/app/FileWriter.swift"
  [=[func f() { try "".write(to: url, atomically: true, encoding: .utf8) }
]=])
run_case(fs_mac_moved "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "app/FileWriter\\.swift")

# ── filesystem policy (tty) ─────────────────────────────────────────

set(ft "${root}/fs_tty_owner")
case_file("${ft}" "src/platform/tty/tty_file_io.c"
  [=[void f(void) { readlink("x", 0, 0); }
]=])
run_case(fs_tty_owner "${tests_dir}/check_fs_policy_tty.cmake" "${ft}" TRUE "")

set(ft "${root}/fs_tty_bad")
case_file("${ft}" "src/platform/tty/tty_app.c"
  [=[void f(void) { readlink("x", 0, 0); }
]=])
run_case(fs_tty_bad "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "tty_app\\.c")

# ── filesystem policy: tokens previously outside the lists ─────────

set(fw "${root}/fs_win_shcreate_bad")
case_file("${fw}" "src/platform/win32/sub/evil.cpp"
  [=[void f(void) { SHCreateItemFromParsingName(L"x", 0, 0, 0); }
]=])
run_case(fs_win_shcreate_bad "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "SHCreateItemFromParsingName\\(")

set(fw "${root}/fs_win_shcreate_owner")
case_file("${fw}" "src/platform/win32/win_dlg_system.cpp"
  [=[void f(void) { SHCreateItemFromParsingName(L"x", 0, 0, 0); }
]=])
run_case(fs_win_shcreate_owner "${tests_dir}/check_fs_policy.cmake" "${fw}"
         TRUE "")

set(fw "${root}/fs_win_fileinfo_bad")
case_file("${fw}" "src/platform/win32/sub/evil.c"
  [=[void f(void) { GetFileInformationByHandle(0, 0); }
]=])
run_case(fs_win_fileinfo_bad "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "GetFileInformationByHandle\\(")

set(fw "${root}/fs_win_fileinfo_owner")
case_file("${fw}" "src/platform/win32/win_file_io.c"
  [=[void f(void) { GetFileInformationByHandle(0, 0); }
]=])
run_case(fs_win_fileinfo_owner "${tests_dir}/check_fs_policy.cmake" "${fw}"
         TRUE "")

set(fm "${root}/fs_mac_resource_bad")
case_file("${fm}" "src/platform/mac/app/AppController.swift"
  [=[func f() { _ = url.resourceValues(forKeys: []) }
]=])
run_case(fs_mac_resource_bad "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "resourceValues\\(")

set(fm "${root}/fs_mac_resource_owner")
case_file("${fm}" "src/platform/mac/io/RecoveryStore.swift"
  [=[func f() { _ = url.resourceValues(forKeys: []) }
]=])
run_case(fs_mac_resource_owner "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         TRUE "")

set(ft "${root}/fs_tty_fsync_bad")
case_file("${ft}" "src/platform/tty/tty_app.c"
  [=[void f(void) { fsync(0); }
]=])
run_case(fs_tty_fsync_bad "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "fsync\\(")

set(ft "${root}/fs_tty_fsync_owner")
case_file("${ft}" "src/platform/tty/tty_file_io.c"
  [=[void f(void) { fsync(0); }
]=])
run_case(fs_tty_fsync_owner "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         TRUE "")

set(ft "${root}/fs_tty_flock_bad")
case_file("${ft}" "src/platform/tty/tty_app.c"
  [=[void f(void) { flock(0, 0); }
]=])
run_case(fs_tty_flock_bad "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "flock\\(")

set(ft "${root}/fs_tty_flock_owner")
case_file("${ft}" "src/platform/tty/tty_file_io.c"
  [=[void f(void) { flock(0, 0); }
]=])
run_case(fs_tty_flock_owner "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         TRUE "")

# ── deny-list hardening: Win32 tokens and wrappers ─────────────────

set(fw "${root}/fs_win_ansi")
case_file("${fw}" "src/platform/win32/sub/evil_ansi.c"
  [=[void f(void) { CreateFileA("x", 0, 0, 0, 0, 0, 0); }
]=])
run_case(fs_win_ansi "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "CreateFileA\\(")

set(fw "${root}/fs_win_wstat")
case_file("${fw}" "src/platform/win32/sub/evil_wstat.c"
  [=[void f(void) { _wstat64i32(0, 0); }
]=])
run_case(fs_win_wstat "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "_wstat64i32\\(")

set(fw "${root}/fs_win_narrow_stat")
case_file("${fw}" "src/platform/win32/sub/evil_stat.c"
  [=[void f(void) { _stat("x", 0); }
]=])
run_case(fs_win_narrow_stat "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "_stat\\(")

set(fw "${root}/fs_win_secure_stdio")
case_file("${fw}" "src/platform/win32/sub/evil_fopen_s.c"
  [=[void f(void) { fopen_s(0, "x", "r"); }
]=])
run_case(fs_win_secure_stdio "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "fopen_s\\(")

set(fw "${root}/fs_win_call_space")
case_file("${fw}" "src/platform/win32/sub/evil_space.c"
  [=[void f(void) { _open ("x", 0); }
]=])
run_case(fs_win_call_space "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "_open\\(")

set(fw "${root}/fs_win_boundary_ok")
case_file("${fw}" "src/platform/win32/win_find_extra.c"
  [=[void win_find_open(void); int _opent(void); int statt(void);
]=])
run_case(fs_win_boundary_ok "${tests_dir}/check_fs_policy.cmake" "${fw}" TRUE "")

set(fw "${root}/fs_win_wrapper_bad")
case_file("${fw}" "src/platform/win32/win_find.c"
  [=[void f(void) { win_file_stat(0); }
]=])
run_case(fs_win_wrapper_bad "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "win_file_stat\\(")

set(fw "${root}/fs_win_wrapper_moved")
case_file("${fw}" "src/platform/win32/sub/win_main_mru.c"
  [=[void f(void) { win_file_stat(0); }
]=])
run_case(fs_win_wrapper_moved "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "win_file_stat\\(")

set(fw "${root}/fs_win_wrapper_ok")
case_file("${fw}" "src/platform/win32/win_main_mru.c"
  [=[void f(void) { win_file_stat(0); }
]=])
run_case(fs_win_wrapper_ok "${tests_dir}/check_fs_policy.cmake" "${fw}" TRUE "")

set(fw "${root}/fs_win_stat_ex_ok")
case_file("${fw}" "src/platform/win32/win_main_save.c"
  [=[void f(void) { win_file_stat_ex(0, 0); }
]=])
run_case(fs_win_stat_ex_ok "${tests_dir}/check_fs_policy.cmake" "${fw}" TRUE "")

set(fw "${root}/fs_win_capped_ok")
case_file("${fw}" "src/platform/win32/win_session.c"
  [=[void f(void) { win_file_read_bytes_capped(0, 0, 0, 0, 0, 0); }
]=])
run_case(fs_win_capped_ok "${tests_dir}/check_fs_policy.cmake" "${fw}" TRUE "")

set(fw "${root}/fs_win_owner_new_tokens")
case_file("${fw}" "src/platform/win32/win_file_io.c"
  [=[void f(void) { CreateFileA("x", 0, 0, 0, 0, 0, 0); _wstat64i32(0, 0); }
]=])
run_case(fs_win_owner_new_tokens "${tests_dir}/check_fs_policy.cmake" "${fw}"
         TRUE "")

set(fw "${root}/fs_win_forbid_ansi")
case_file("${fw}" "src/platform/win32/win_ok.c"
  [=[void f(void) { }
]=])
case_file("${fw}" "src/evil.c"
  [=[void f(void) { SHGetFileInfoA(0, 0, 0, 0, 0); }
]=])
run_case(fs_win_forbid_ansi "${tests_dir}/check_fs_policy.cmake" "${fw}"
         FALSE "SHGetFileInfoA")

# ── deny-list hardening: tty tokens and wrappers ───────────────────

set(ft "${root}/fs_tty_fchmod")
case_file("${ft}" "src/platform/tty/tty_render.c"
  [=[void f(void) { fchmod(1, 0600); }
]=])
run_case(fs_tty_fchmod "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "fchmod")

set(ft "${root}/fs_tty_futimes")
case_file("${ft}" "src/platform/tty/tty_render.c"
  [=[void f(void) { futimes(1, 0); }
]=])
run_case(fs_tty_futimes "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "futimes")

set(ft "${root}/fs_tty_at_family")
case_file("${ft}" "src/platform/tty/tty_render.c"
  [=[void f(void) { mkdirat(1, "x", 0700); linkat(1, "a", 2, "b", 0);
                  symlinkat("a", 1, "b"); }
]=])
run_case(fs_tty_at_family "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "mkdirat\\(")

set(ft "${root}/fs_tty_access_space")
case_file("${ft}" "src/platform/tty/tty_render.c"
  [=[/* access (the cache) */ void f(void) { }
]=])
run_case(fs_tty_access_space "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "access\\(")

set(ft "${root}/fs_tty_wrapper_bad")
case_file("${ft}" "src/platform/tty/tty_render.c"
  [=[void f(void) { tty_file_stat_ex(0, 0); }
]=])
run_case(fs_tty_wrapper_bad "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "tty_file_stat_ex\\(")

set(ft "${root}/fs_tty_wrapper_moved")
case_file("${ft}" "src/platform/tty/sub/tty_session.c"
  [=[void f(void) { tty_file_stat_ex(0, 0); }
]=])
run_case(fs_tty_wrapper_moved "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         FALSE "tty_file_stat_ex\\(")

set(ft "${root}/fs_tty_wrapper_ok")
case_file("${ft}" "src/platform/tty/tty_session.c"
  [=[void f(void) { tty_file_stat_ex(0, 0); }
]=])
run_case(fs_tty_wrapper_ok "${tests_dir}/check_fs_policy_tty.cmake" "${ft}" TRUE "")

set(ft "${root}/fs_tty_owner_new_tokens")
case_file("${ft}" "src/platform/tty/tty_file_io.c"
  [=[void f(void) { fchmod(1, 0600); unlinkat(1, "x", 0); }
]=])
run_case(fs_tty_owner_new_tokens "${tests_dir}/check_fs_policy_tty.cmake" "${ft}"
         TRUE "")

# ── deny-list hardening: mac tokens, open rule and wrappers ────────

set(fm "${root}/fs_mac_darwin_access")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() { _ = Darwin.access("x", 0) }
]=])
run_case(fs_mac_darwin_access "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "access")

set(fm "${root}/fs_mac_open_flags")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() { let fd = open(path, O_RDONLY) }
]=])
run_case(fs_mac_open_flags "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "POSIX open")

set(fm "${root}/fs_mac_open_space")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() { let fd = open (path, O_RDONLY) }
]=])
run_case(fs_mac_open_space "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "POSIX open")

set(fm "${root}/fs_mac_open_multiline")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() {
    let fd = open(
        path, O_RDONLY)
}
]=])
run_case(fs_mac_open_multiline "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "POSIX open")

set(fm "${root}/fs_mac_open_forms_ok")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[static func open(path: String) -> Int { return 0 }
func g() { _ = openDisk(path, O_RDONLY); _ = openDocument(nil);
           _ = openGroup(); _ = options.remove(.x); _ = open(path, flags) }
]=])
run_case(fs_mac_open_forms_ok "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         TRUE "")

set(fm "${root}/fs_mac_recovery_darwin_open")
case_file("${fm}" "src/platform/mac/io/RecoveryStore.swift"
  [=[func f() { let fd = directory.path.withCString { Darwin.open($0, O_RDONLY) } }
]=])
run_case(fs_mac_recovery_darwin_open "${tests_dir}/check_fs_policy_mac.cmake"
         "${fm}" TRUE "")

set(fm "${root}/fs_mac_wrapper_bad")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() { _ = MacFileStat.capture(path) }
]=])
run_case(fs_mac_wrapper_bad "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "MacFileStat.capture")

set(fm "${root}/fs_mac_wrapper_moved")
case_file("${fm}" "src/platform/mac/sub/MacSession.swift"
  [=[func f() { _ = MacFileStat.capture(path) }
]=])
run_case(fs_mac_wrapper_moved "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "MacFileStat.capture")

set(fm "${root}/fs_mac_wrapper_ok")
case_file("${fm}" "src/platform/mac/app/MacSession.swift"
  [=[func f() { _ = MacFileStat.capture(path) }
]=])
run_case(fs_mac_wrapper_ok "${tests_dir}/check_fs_policy_mac.cmake" "${fm}" TRUE "")

set(fm "${root}/fs_mac_filemanager")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() { _ = FileManager.default }
]=])
run_case(fs_mac_filemanager "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "FileManager")

set(fm "${root}/fs_mac_panel")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() { _ = NSOpenPanel() }
]=])
run_case(fs_mac_panel "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "NSOpenPanel")

set(fm "${root}/fs_mac_xattr_f")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() { _ = fgetxattr(0, 0, 0, 0, 0, 0) }
]=])
run_case(fs_mac_xattr_f "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "fgetxattr")

set(fm "${root}/fs_mac_lstat")
case_file("${fm}" "src/platform/mac/app/Evil.swift"
  [=[func f() { _ = lstat(path, &st) }
]=])
run_case(fs_mac_lstat "${tests_dir}/check_fs_policy_mac.cmake" "${fm}"
         FALSE "lstat")
# ── deny-list hardening: core FS ban ───────────────────────────────

set(fc "${root}/core_fs_fopen")
case_file("${fc}" "src/core/brd_bad.c"
  [=[void f(void) { fopen("x", "r"); }
]=])
run_case(core_fs_fopen "${tests_dir}/check_core_pure.cmake" "${fc}"
         FALSE "filesystem call")

set(fc "${root}/core_fs_fopen_s")
case_file("${fc}" "src/core/brd_bad.c"
  [=[void f(void) { fopen_s(0, "x", "r"); }
]=])
run_case(core_fs_fopen_s "${tests_dir}/check_core_pure.cmake" "${fc}"
         FALSE "fopen_s")

set(fc "${root}/core_fs_identifier_ok")
case_file("${fc}" "src/core/brd_doc.c"
  [=[void brd_doc_open(void); void brd_mru_remove(void);
]=])
run_case(core_fs_identifier_ok "${tests_dir}/check_core_pure.cmake" "${fc}" TRUE "")

set(fc "${root}/core_fs_miniz")
case_file("${fc}" "src/core/lex/miniz/evil.c"
  [=[void f(void) { fopen("x", "r"); }
]=])
run_case(core_fs_miniz "${tests_dir}/check_core_pure.cmake" "${fc}"
         FALSE "filesystem call")

# ── release notes markers ──────────────────────────────────────────

set(rn "${root}/release_notes_good")
case_file("${rn}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    runs-on: ubuntu-22.04
    steps:
      - name: Publish
        with:
          body: |
            Bred4 X.Y.Z - beta update.

            **In this build**
            <!-- bred4:update-notes -->
            - One change
            - Another change
            <!-- /bred4:update-notes -->
]=])
run_case(release_notes_good "${tests_dir}/check_release_notes.cmake" "${rn}"
         TRUE "")

set(rn_crlf "jobs:\n  publish:\n    runs-on: ubuntu-22.04\n    steps:\n      - name: Publish\n        with:\n          body: |\r\n            Bred4 X.Y.Z\r\n            <!-- bred4:update-notes -->\r\n            - One change\r\n            <!-- /bred4:update-notes -->\r\n")
case_file("${root}/release_notes_crlf" ".github/workflows/release.yml"
          "${rn_crlf}")
run_case(release_notes_crlf "${tests_dir}/check_release_notes.cmake"
         "${root}/release_notes_crlf" TRUE "")

set(rn_star "${root}/release_notes_star")
case_file("${rn_star}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            <!-- bred4:update-notes -->
            * Star bullet
            <!-- /bred4:update-notes -->
]=])
run_case(release_notes_star "${tests_dir}/check_release_notes.cmake" "${rn_star}"
         TRUE "")

run_case(release_notes_missing "${tests_dir}/check_release_notes.cmake"
         "${root}/release_notes_missing" FALSE "workflow file not found")

set(rn_nobody "${root}/release_notes_nobody")
case_file("${rn_nobody}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    runs-on: ubuntu-22.04
    steps:
      - run: echo hi
]=])
run_case(release_notes_nobody "${tests_dir}/check_release_notes.cmake"
         "${rn_nobody}" FALSE "publish body: \\| block not found")

set(rn_nobegin "${root}/release_notes_nobegin")
case_file("${rn_nobegin}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            <!-- /bred4:update-notes -->
            - One change
]=])
run_case(release_notes_nobegin "${tests_dir}/check_release_notes.cmake"
         "${rn_nobegin}" FALSE "begin marker is missing")

set(rn_noend "${root}/release_notes_noend")
case_file("${rn_noend}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            <!-- bred4:update-notes -->
            - One change
]=])
run_case(release_notes_noend "${tests_dir}/check_release_notes.cmake"
         "${rn_noend}" FALSE "end marker is missing")

set(rn_dupbegin "${root}/release_notes_dupbegin")
case_file("${rn_dupbegin}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            <!-- bred4:update-notes -->
            <!-- bred4:update-notes -->
            - One change
            <!-- /bred4:update-notes -->
]=])
run_case(release_notes_dupbegin "${tests_dir}/check_release_notes.cmake"
         "${rn_dupbegin}" FALSE "begin marker is duplicated")

set(rn_dupend "${root}/release_notes_dupend")
case_file("${rn_dupend}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            <!-- bred4:update-notes -->
            - One change
            <!-- /bred4:update-notes -->
            <!-- /bred4:update-notes -->
]=])
run_case(release_notes_dupend "${tests_dir}/check_release_notes.cmake"
         "${rn_dupend}" FALSE "end marker is duplicated")

set(rn_outside "${root}/release_notes_outside")
case_file("${rn_outside}" ".github/workflows/release.yml"
  [=[# <!-- bred4:update-notes -->
# <!-- /bred4:update-notes -->
jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            Bred4 X.Y.Z
]=])
run_case(release_notes_outside "${tests_dir}/check_release_notes.cmake"
         "${rn_outside}" FALSE "markers exist outside the release body")

set(rn_reverse "${root}/release_notes_reverse")
case_file("${rn_reverse}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            <!-- /bred4:update-notes -->
            - One change
            <!-- bred4:update-notes -->
]=])
run_case(release_notes_reverse "${tests_dir}/check_release_notes.cmake"
         "${rn_reverse}" FALSE "begin marker must precede end marker")

set(rn_empty "${root}/release_notes_empty")
case_file("${rn_empty}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            <!-- bred4:update-notes -->

            <!-- /bred4:update-notes -->
]=])
run_case(release_notes_empty "${tests_dir}/check_release_notes.cmake"
         "${rn_empty}" FALSE "update-notes section is empty")

set(rn_nobullet "${root}/release_notes_nobullet")
case_file("${rn_nobullet}" ".github/workflows/release.yml"
  [=[jobs:
  publish:
    steps:
      - name: Publish
        with:
          body: |
            <!-- bred4:update-notes -->
            Plain prose without a bullet
            <!-- /bred4:update-notes -->
]=])
run_case(release_notes_nobullet "${tests_dir}/check_release_notes.cmake"
         "${rn_nobullet}" FALSE "update-notes section has no list items")

# ── ctest skip parser ───────────────────────────────────────────────

run_junit_case(junit_ok
  [=[<testsuites><testsuite name="x" tests="1" skipped="0"></testsuite></testsuites>
]=] TRUE "")

run_junit_case(junit_skipped
  [=[<testsuites><testsuite name="x" tests="1" skipped="1"><testcase name="test_skipped" status="notrun"><skipped message="SKIP_RETURN_CODE=77"/></testcase></testsuite></testsuites>
]=] FALSE "test_skipped")

run_junit_case(junit_no_attr
  [=[<testsuites><testsuite name="x" tests="1"></testsuite></testsuites>
]=] FALSE "skipped attribute")

if (failures)
  message(FATAL_ERROR "policy selftest FAILED:\n${failures}")
endif()

message(STATUS "policy selftest: OK")
