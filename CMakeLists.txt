cmake_minimum_required(VERSION 3.28)
# CMP0157 NEW: let Swift_COMPILATION_MODE choose the mode and keep the
# compile and link steps separate; the OLD single-driver -emit-executable
# form intermittently leaves a temporary swiftmodule the linker cannot
# resolve (cannotResolveTempPath). Guarded: CMake < 3.29 stays OLD.
if (POLICY CMP0157)
  cmake_policy(SET CMP0157 NEW)
endif()
project(bred4 VERSION 0.4.0 LANGUAGES C CXX)

# ReleaseStatic is generated for multi-config Visual Studio too, so the
# release workflow can build the self-contained Windows asset with MSBuild.
if (CMAKE_CONFIGURATION_TYPES AND MSVC)
  list(APPEND CMAKE_CONFIGURATION_TYPES ReleaseStatic)
  list(REMOVE_DUPLICATES CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_CONFIGURATION_TYPES "${CMAKE_CONFIGURATION_TYPES}"
      CACHE STRING "" FORCE)
endif()

# macOS bundle version: the product version unless a tag build overrides it.
# PROJECT_VERSION is not cached, so existing build trees follow the bump.
set(BRED4_APP_VERSION_OVERRIDE "" CACHE STRING "macOS bundle version override (tag builds)")
if (BRED4_APP_VERSION_OVERRIDE)
  set(BRED4_APP_VERSION "${BRED4_APP_VERSION_OVERRIDE}")
else()
  set(BRED4_APP_VERSION "${PROJECT_VERSION}")
endif()
set(BRED4_APP_BUILD "1" CACHE STRING "macOS bundle build number")

# AddressSanitizer: MSVC and clang/gcc paths. The Asan tree is C + tty
# tests only, so the Swift targets below are not created there.
option(BRED4_ASAN "Build with AddressSanitizer" OFF)

# UndefinedBehaviorSanitizer: clang/gcc only. The UBSan tree is C +
# tty tests only, so the Swift targets below are not created there.
option(BRED4_UBSAN "Build with UndefinedBehaviorSanitizer" OFF)

# ThreadSanitizer: clang/gcc only. The TSan tree is C + tty tests only,
# so the Swift targets below are not created there.
option(BRED4_TSAN "Build with ThreadSanitizer" OFF)

# macOS GUI line (M9): the Swift platform layer builds only under the Ninja
# generator ??? the only one with Swift support in CMake.
set(BRED4_MAC_SWIFT OFF)
if (APPLE AND CMAKE_GENERATOR STREQUAL "Ninja"
    AND NOT BRED4_ASAN AND NOT BRED4_UBSAN AND NOT BRED4_TSAN)
  enable_language(Swift)
  set(BRED4_MAC_SWIFT ON)
  # CMP0157 NEW: the mode flags live in the compilation-mode property, not
  # in the per-configuration flags. Keep debug rebuilds incremental and
  # release whole-module, as the old policy did.
  if (CMAKE_BUILD_TYPE STREQUAL "Debug" OR CMAKE_BUILD_TYPE STREQUAL "")
    set(CMAKE_Swift_COMPILATION_MODE incremental)
  else()
    set(CMAKE_Swift_COMPILATION_MODE wholemodule)
  endif()
  # Build directories configured before the policy switch still carry the
  # old -incremental/-wmo copies; strip them so the mode is not duplicated
  # and the link step does not warn.
  string(REPLACE "-incremental" "" CMAKE_Swift_FLAGS_DEBUG
         "${CMAKE_Swift_FLAGS_DEBUG}")
  string(REPLACE "-wmo" "" CMAKE_Swift_FLAGS_RELEASE
         "${CMAKE_Swift_FLAGS_RELEASE}")
  string(REPLACE "-wmo" "" CMAKE_Swift_FLAGS_MINSIZEREL
         "${CMAKE_Swift_FLAGS_MINSIZEREL}")
  string(REPLACE "-wmo" "" CMAKE_Swift_FLAGS_RELWITHDEBINFO
         "${CMAKE_Swift_FLAGS_RELWITHDEBINFO}")
endif()

if (APPLE AND NOT BRED4_MAC_SWIFT)
  if (BRED4_ASAN OR BRED4_UBSAN OR BRED4_TSAN)
    message(STATUS "Swift/GUI targets are not built in sanitizer trees")
  else()
    message(WARNING
      "Swift/GUI targets are not built: the macOS app, smoke, test_*_mac "
      "and perf targets are missing and ctest counts will be lower. "
      "Configure with -G Ninja for the full macOS build.")
  endif()
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if (WIN32)
  add_compile_definitions(_WIN32_WINNT=0x0601 WINVER=0x0601 NTDDI_VERSION=0x06010000 UNICODE _UNICODE)
endif()
if (MSVC)
  add_compile_options(/W4 /utf-8)
  # Control Flow Guard: the compiler emits the check calls and the linker
  # builds the guard table, so both sides carry the flag.
  add_compile_options(/guard:cf)
  add_link_options(/guard:cf)
  # MSVC keeps the C11 atomics in <stdatomic.h> behind this switch in
  # C17 mode; the core uses them for the doc-id counter and lex
  # counters shared with the print worker thread.
  add_compile_options($<$<COMPILE_LANGUAGE:C>:/experimental:c11atomics>)
  # VS 2022 17.10+ headers make std::mutex/condition_variable constexpr
  # constructible; such binaries need msvcp140.dll >= 14.40 and crash on
  # the first lock with older runtimes (Win7 ships an old redist).
  # The macro restores the in-situ init path available since VS 2015.
  add_compile_definitions(_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
else()
  add_compile_options($<$<COMPILE_LANGUAGE:C>:-Wall> $<$<COMPILE_LANGUAGE:C>:-Wextra>)
endif()

# AddressSanitizer. MSVC: /RTC1 conflicts with the instrumentation. The
# C/CXX language genexes on clang/gcc keep the instrumented flags off any
# Swift compile/link (the Swift targets do not exist in the Asan tree, so
# the genexes are a guard against re-enabling them there later).
if (BRED4_ASAN)
  if (MSVC)
    string(REPLACE "/RTC1" "" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
    string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    add_compile_options(/fsanitize=address)
    add_link_options(/fsanitize=address)
  else()
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=address>
                        $<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer>)
    add_link_options($<$<LINK_LANGUAGE:C,CXX>:-fsanitize=address>)
  endif()
endif()

# UndefinedBehaviorSanitizer. Kept separate from ASan: the two runtimes
# are not combined in one gate. MSVC has no UBSan.
if (BRED4_UBSAN)
  if (MSVC)
    message(FATAL_ERROR "BRED4_UBSAN is not supported with MSVC")
  endif ()
  if (BRED4_ASAN)
    message(FATAL_ERROR "BRED4_UBSAN and BRED4_ASAN are separate gates")
  endif ()
  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=undefined>
                      $<$<COMPILE_LANGUAGE:C,CXX>:-fno-sanitize-recover=all>
                      $<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer>)
  add_link_options($<$<LINK_LANGUAGE:C,CXX>:-fsanitize=undefined>)
endif()

# ThreadSanitizer. Separate from ASan/UBSan: the runtimes do not combine.
# MSVC has no TSan.
if (BRED4_TSAN)
  if (MSVC)
    message(FATAL_ERROR "BRED4_TSAN is not supported with MSVC")
  endif ()
  if (BRED4_ASAN OR BRED4_UBSAN)
    message(FATAL_ERROR "BRED4_TSAN is a separate gate")
  endif ()
  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=thread>
                      $<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer>)
  add_link_options($<$<LINK_LANGUAGE:C,CXX>:-fsanitize=thread>)
endif()

# Warnings are errors for our code; bred4_bench (vendored ubench.h) is exempt.
function(bred4_warnings_as_errors target)
  if (MSVC)
    target_compile_options(${target} PRIVATE /WX)
  else()
    target_compile_options(${target} PRIVATE -Werror)
  endif()
endfunction()

# DebugStatic: Debug parity on a static CRT ??? deploys to clean machines
# without the non-redistributable VC debug DLLs (VCRUNTIME140d etc.)
# ReleaseStatic is its optimized counterpart: the Win7/clean-machine build,
# independent of the VC redistributable (14.40+ no longer supports Win7).
if (MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY
      "MultiThreaded$<$<CONFIG:Debug,DebugStatic>:Debug>$<$<NOT:$<CONFIG:DebugStatic,ReleaseStatic>>:DLL>")
endif()
foreach(lang C CXX)
  set(CMAKE_${lang}_FLAGS_DEBUGSTATIC "${CMAKE_${lang}_FLAGS_DEBUG}")
  set(CMAKE_${lang}_FLAGS_RELEASESTATIC "${CMAKE_${lang}_FLAGS_RELEASE}")
endforeach()
set(CMAKE_EXE_LINKER_FLAGS_DEBUGSTATIC "${CMAKE_EXE_LINKER_FLAGS_DEBUG}")
set(CMAKE_EXE_LINKER_FLAGS_RELEASESTATIC "${CMAKE_EXE_LINKER_FLAGS_RELEASE}")

# ?????? core: portable C17, no windows.h (enforced by the core_pure test) ??????

set(BRED4_CORE_SOURCES
  src/core/flo_pool.c
  src/core/brd_oom.c
  src/core/brd_alloc.c
  src/core/brd_file.c
  src/core/brd_codepages.c
  src/core/brd_detect.c
  src/core/brd_file_types.c
  src/core/brd_sesc.c
  src/core/brd_clip.c
  src/core/brd_gap.c
  src/core/brd_history.c
  src/core/brd_doc.c
  src/core/brd_doc_series.c
  src/core/brd_doc_block.c
  src/core/brd_doc_undo.c
  src/core/brd_save.c
  src/core/brd_snapshot.c
  src/core/brd_print.c
  src/core/brd_print_spans.c
  src/core/brd_view.c
  src/core/brd_edit_core.c
  src/core/brd_edit_find.c
  src/core/brd_edit_persist.c
  src/core/brd_edit_block.c
  src/core/brd_edit_clip.c
  src/core/brd_edit_wrap.c
  src/core/brd_edit_move.c
  src/core/brd_unicode_tables.c
  src/core/brd_eaw.c
  src/core/brd_invis.c
  src/core/brd_width.c
  src/core/brd_width_table.c
  src/core/brd_cluster.c
  src/core/brd_deriv.c
  src/core/brd_grid.c
  src/core/brd_wrap.c
  src/core/brd_word.c
  src/core/brd_indent.c
  src/core/brd_fold_table.c
  src/core/brd_search.c
  src/core/brd_ini.c
  src/core/brd_view_persist.c
  src/core/brd_find_prefs.c
  src/core/brd_mru.c
  src/core/brd_update.c
  src/core/lex/brd_lang.c
  src/core/lex/brd_lang_table.c
  src/core/lex/brd_lex.c
  src/core/lex/brd_lex_a.c
  src/core/lex/brd_lex_b.c
  src/core/lex/brd_lex_scan_b.c
  src/core/lex/brd_lex_spans.c
  src/core/lex/brd_lex_tables_registry.c
  src/core/lex/types/brd_lex_tables_json.c
  src/core/lex/types/brd_lex_tables_js.c
  src/core/lex/types/brd_lex_tables_ts.c
  src/core/lex/types/brd_lex_tables_css.c
  src/core/lex/types/brd_lex_tables_md.c
  src/core/lex/types/brd_lex_tables_cs.c
  src/core/lex/types/brd_lex_tables_ps.c
  src/core/lex/types/brd_lex_tables_html.c
  src/core/lex/types/brd_lex_tables_xml.c
  src/core/lex/types/brd_lex_tables_ini.c
  src/core/lex/types/brd_lex_tables_bat.c
  src/core/lex/types/brd_lex_tables_csv.c
  src/core/lex/types/brd_lex_tables_scsv.c
  src/core/lex/types/brd_lex_tables_tsv.c
  src/core/lex/types/brd_lex_tables_php.c
  src/core/lex/types/brd_lex_tables_yaml.c
  src/core/lex/types/brd_lex_tables_shaderlab.c
  src/core/lex/types/brd_lex_tables_hlsl.c
  src/core/lex/types/brd_lex_tables_haxe.c
  src/core/lex/types/brd_lex_tables_as3.c
  src/core/lex/types/brd_lex_tables_cpp.c
  src/core/lex/types/brd_lex_tables_python.c
  src/core/lex/types/brd_lex_tables_reg.c
  src/core/lex/types/brd_lex_tables_cmake.c
  src/core/lex/types/brd_lex_tables_winscp.c
  src/core/lex/types/brd_lex_tables_sh.c
  src/core/lex/types/brd_lex_tables_swift.c
  src/core/lex/types/brd_lex_tables_diff.c
  src/core/lex/types/brd_lex_tables_git_commit.c
  src/core/lex/types/brd_lex_tables_git_rebase.c
  src/core/lex/types/brd_lex_tables_docker.c
  src/core/lex/types/brd_lex_tables_make.c
  src/core/lex/types/brd_lex_tables_nginx.c
  src/core/lex/types/brd_lex_tables_apache.c
  src/core/lex/types/brd_lex_tables_samba.c
  src/core/lex/types/brd_lex_tables_systemd.c
  src/core/lex/types/brd_lex_tables_ssh.c
  src/core/lex/types/brd_lex_tables_systemverilog.c
  src/core/lex/types/brd_lex_tables_tcl.c
  src/core/lex/types/brd_lex_tables_surfer.c
  src/core/lex/types/brd_lex_tables_lsdyna.c
  src/core/lex/types/brd_lex_tables_lsprepost.c
  src/core/lex/types/brd_lex_tables_latex.c
  src/core/lex/brd_lex_vm_blob.c
  src/core/lex/brd_lex_inflate.c
  src/core/lex/miniz/miniz_tinfl.c
  src/core/lex/types/brd_lex_vm_blob_json.c
  src/core/lex/types/brd_lex_vm_blob_ini.c
  src/core/lex/types/brd_lex_vm_blob_bat.c
  src/core/lex/types/brd_lex_vm_blob_html.c
  src/core/lex/types/brd_lex_vm_blob_js.c
  src/core/lex/types/brd_lex_vm_blob_css.c
  src/core/lex/types/brd_lex_vm_blob_xml.c
  src/core/lex/types/brd_lex_vm_blob_md.c
  src/core/lex/types/brd_lex_vm_blob_php.c
  src/core/lex/types/brd_lex_vm_blob_yaml.c
  src/core/lex/types/brd_lex_vm_blob_shaderlab.c
  src/core/lex/types/brd_lex_vm_blob_hlsl.c
  src/core/lex/types/brd_lex_vm_blob_haxe.c
  src/core/lex/types/brd_lex_vm_blob_as3.c
  src/core/lex/types/brd_lex_vm_blob_cpp.c
  src/core/lex/types/brd_lex_vm_blob_python.c
  src/core/lex/types/brd_lex_vm_blob_ts.c
  src/core/lex/types/brd_lex_vm_blob_cs.c
  src/core/lex/types/brd_lex_vm_blob_ps.c
  src/core/lex/types/brd_lex_vm_blob_reg.c
  src/core/lex/types/brd_lex_vm_blob_cmake.c
  src/core/lex/types/brd_lex_vm_blob_sh.c
  src/core/lex/types/brd_lex_vm_blob_swift.c
  src/core/lex/types/brd_lex_vm_blob_diff.c
  src/core/lex/types/brd_lex_vm_blob_git_commit.c
  src/core/lex/types/brd_lex_vm_blob_git_rebase.c
  src/core/lex/types/brd_lex_vm_blob_docker.c
  src/core/lex/types/brd_lex_vm_blob_make.c
  src/core/lex/types/brd_lex_vm_blob_systemverilog.c
  src/core/lex/types/brd_lex_vm_blob_tcl.c
  src/core/lex/types/brd_lex_vm_blob_latex.c
  src/core/lex/brd_lex_vm.c
  src/core/brd_bracket.c
  src/core/diag/brd_diag.c
  src/core/diag/brd_diag_json.c
  src/core/diag/brd_diag_markup.c
  src/core/diag/brd_diag_css.c
  src/core/diag/brd_diag_csv.c
  src/core/diag/brd_diag_sv.c
  src/core/diag/brd_diag_tcl.c
  src/core/diag/brd_diag_bat.c
  src/core/diag/brd_diag_reg.c
  src/core/diag/brd_diag_ini.c
  src/core/diag/brd_diag_nginx.c
  src/core/diag/brd_diag_apache.c
  src/core/diag/brd_diag_ssh.c
  src/core/diag/brd_diag_cmake.c
  src/core/diag/brd_diag_docker.c
  src/core/diag/brd_diag_make.c
  src/core/diag/brd_diag_yaml.c
  src/core/diag/brd_diag_md.c
  src/core/diag/brd_diag_latex.c
  src/core/diag/brd_json_dom.c
  src/core/diag/brd_schema.c
  src/core/diag/brd_schema_data.c
)

add_library(bred4_core_objs OBJECT ${BRED4_CORE_SOURCES})
target_include_directories(bred4_core_objs PUBLIC src)
bred4_warnings_as_errors(bred4_core_objs)
target_compile_definitions(bred4_core_objs PRIVATE
  $<$<CONFIG:Debug,DebugStatic>:FLO_DEBUG_MODE=2>)

# Tests always run the full verify chain, including Release: the production
# core stays silent there, but ctest must not lose brd_doc_verify/self-tests.
add_library(bred4_core_test_objs OBJECT ${BRED4_CORE_SOURCES})
target_include_directories(bred4_core_test_objs PUBLIC src)
bred4_warnings_as_errors(bred4_core_test_objs)
target_compile_definitions(bred4_core_test_objs PRIVATE FLO_DEBUG_MODE=2)

add_library(bred4_core STATIC $<TARGET_OBJECTS:bred4_core_objs>)
target_include_directories(bred4_core PUBLIC src)
add_library(bred4_core_test STATIC $<TARGET_OBJECTS:bred4_core_test_objs>)
target_include_directories(bred4_core_test PUBLIC src)

# ?????? TTY primitives + app (T2/T3.1): POSIX-only platform layer ???????????????????????????

if (NOT WIN32)
  set(BRED4_TTY_SOURCES
      src/platform/tty/tty_vmem.c
      src/platform/tty/tty_decode.c
      src/platform/tty/tty_paint.c
      src/platform/tty/tty_clip.c
      src/platform/tty/tty_term.c
      src/platform/tty/tty_file_io.c
      src/platform/tty/tty_file_error.c
      src/platform/tty/tty_diag.c
      src/platform/tty/tty_signal.c
      src/platform/tty/tty_sha256.c
      src/platform/tty/tty_elevate.c
      src/platform/tty/tty_path_hist.c
      src/platform/tty/tty_theme.c
      src/platform/tty/tty_clip_exec.c
      src/platform/tty/tty_exec.c
      src/platform/tty/tty_scan.c
      src/platform/tty/tty_cli.c
      src/platform/tty/tty_print.c
      src/platform/tty/tty_print_exec.c
      src/platform/tty/tty_print_font.c
      src/platform/tty/tty_print_pdf.c
      src/platform/tty/tty_print_font_blob.c)
  add_library(bred4_tty_objs OBJECT ${BRED4_TTY_SOURCES})
  target_include_directories(bred4_tty_objs PUBLIC src)
  bred4_warnings_as_errors(bred4_tty_objs)
  target_compile_definitions(bred4_tty_objs PRIVATE
    $<$<CONFIG:Debug,DebugStatic>:FLO_DEBUG_MODE=2>)
  add_library(bred4_tty_test_objs OBJECT ${BRED4_TTY_SOURCES})
  target_include_directories(bred4_tty_test_objs PUBLIC src)
  bred4_warnings_as_errors(bred4_tty_test_objs)
  target_compile_definitions(bred4_tty_test_objs PRIVATE FLO_DEBUG_MODE=2)

  set(BRED4_TTY_APP_SOURCES
      src/platform/tty/tty_app.c
      src/platform/tty/tty_menu.c
      src/platform/tty/tty_prompt.c
      src/platform/tty/tty_recovery.c
      src/platform/tty/tty_settings.c
      src/platform/tty/tty_session.c
      src/platform/tty/tty_render.c
      src/platform/tty/tty_keys.c)
  add_library(bred4_tty_app_objs OBJECT ${BRED4_TTY_APP_SOURCES})
  target_include_directories(bred4_tty_app_objs PUBLIC src)
  bred4_warnings_as_errors(bred4_tty_app_objs)
  target_compile_definitions(bred4_tty_app_objs PRIVATE
    $<$<CONFIG:Debug,DebugStatic>:FLO_DEBUG_MODE=2>
    BRED4_APP_VERSION="${BRED4_APP_VERSION}")
  add_library(bred4_tty_app_test_objs OBJECT ${BRED4_TTY_APP_SOURCES})
  target_include_directories(bred4_tty_app_test_objs PUBLIC src)
  bred4_warnings_as_errors(bred4_tty_app_test_objs)
  target_compile_definitions(bred4_tty_app_test_objs PRIVATE
    FLO_DEBUG_MODE=2
    BRED4_APP_VERSION="${BRED4_APP_VERSION}")

  # br4: the terminal front-end (tests link the app objects, not main).
  add_executable(bred4_tty src/platform/tty/tty_main.c
    $<TARGET_OBJECTS:bred4_tty_objs>
    $<TARGET_OBJECTS:bred4_tty_app_objs>)
  target_include_directories(bred4_tty PRIVATE src)
  target_link_libraries(bred4_tty PRIVATE bred4_core bred4_glyphs)
  bred4_warnings_as_errors(bred4_tty)
  target_compile_definitions(bred4_tty PRIVATE
    $<$<CONFIG:Debug,DebugStatic>:FLO_DEBUG_MODE=2>)
  set_target_properties(bred4_tty PROPERTIES
    OUTPUT_NAME br4
    SKIP_BUILD_RPATH TRUE
    SKIP_INSTALL_RPATH TRUE)
endif()

# ?????? mac (M9.1): app + Swift tests ???????????????????????????????????????????????????????????????????????????????????????????????????????????????

if (BRED4_MAC_SWIFT)
  # Concurrent Swift driver invocations intermittently fail with
  # "cannotResolveTempPath" (Swift 6.0.2 + Ninja): their link jobs are
  # whole-module compiles, so run at most one at a time.
  set_property(GLOBAL PROPERTY JOB_POOLS bred4_swift_link=1)

  set(BRED4_MAC_MIN_MACOS "${CMAKE_OSX_DEPLOYMENT_TARGET}")
  if (NOT BRED4_MAC_MIN_MACOS)
    set(BRED4_MAC_MIN_MACOS "14.0")
  endif()

  set_source_files_properties(res/bred4.icns PROPERTIES
    MACOSX_PACKAGE_LOCATION Resources)

  add_executable(bred4_mac MACOSX_BUNDLE
    src/platform/mac/app/main.swift
    src/platform/mac/app/AppController.swift
    src/platform/mac/app/DropListSheet.swift
    src/platform/mac/app/FileDropView.swift
    src/platform/mac/app/MacSession.swift
    src/platform/mac/app/MacLog.swift
    src/platform/mac/app/MruStore.swift
    src/platform/mac/app/OpenFileRegistry.swift
    src/platform/mac/app/PathBrief.swift
    src/platform/mac/app/SettingsStore.swift
    src/platform/mac/app/SettingsWindow.swift
    src/platform/mac/edit/EditView.swift
    src/platform/mac/edit/EditView+Debug.swift
    src/platform/mac/edit/StatusBarView.swift
    src/platform/mac/edit/EditState.swift
    src/platform/mac/edit/EditState+Movement.swift
    src/platform/mac/edit/EditState+Editing.swift
    src/platform/mac/edit/EditState+Clipboard.swift
    src/platform/mac/edit/EditState+Block.swift
    src/platform/mac/edit/EditState+History.swift
    src/platform/mac/edit/EditState+Persist.swift
    src/platform/mac/edit/EditState+Composition.swift
    src/platform/mac/edit/EditGeometry.swift
    src/platform/mac/edit/FindController.swift
    src/platform/mac/render/GridMetrics.swift
    src/platform/mac/render/RowSource.swift
    src/platform/mac/render/RowCache.swift
    src/platform/mac/render/CoreTextGrid.swift
    src/platform/mac/render/RowPainter.swift
    src/platform/mac/print/PrintGeometry.swift
    src/platform/mac/print/PrintPainter.swift
    src/platform/mac/print/PrintJob.swift
    src/platform/mac/print/PrintView.swift
    src/platform/mac/print/PrintController.swift
    src/platform/mac/print/PrintAccessoryController.swift
    src/platform/mac/io/DocLoader.swift
    src/platform/mac/io/DropBatchPolicy.swift
    src/platform/mac/io/FileDropPolicy.swift
    src/platform/mac/io/FileErrors.swift
    src/platform/mac/io/FileState.swift
    src/platform/mac/io/FileWriter.swift
    src/platform/mac/io/DiskPolicy.swift
    src/platform/mac/io/SaveBomPolicy.swift
    src/platform/mac/io/QuitPolicy.swift
    src/platform/mac/io/RecoveryStore.swift
    src/platform/mac/io/RestorePolicy.swift
    src/platform/mac/io/StartupPathPolicy.swift
    res/bred4.icns
    src/platform/mac/mac_vmem.c)
  target_include_directories(bred4_mac PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/mac/bridging)
  target_link_libraries(bred4_mac PRIVATE bred4_glyphs)
  set_property(TARGET bred4_mac PROPERTY JOB_POOL_LINK bred4_swift_link)

  set_target_properties(bred4_mac PROPERTIES
    OUTPUT_NAME bred4
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/mac/app/Info.plist.in
    MACOSX_BUNDLE_BUNDLE_NAME Bred4
    MACOSX_BUNDLE_GUI_IDENTIFIER com.bred4.app
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${BRED4_APP_VERSION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${BRED4_APP_BUILD}
    MACOSX_BUNDLE_COPYRIGHT "Copyright ?? 2026 Klug76. MIT License."
    MACOSX_BUNDLE_ICON_FILE bred4.icns)

  add_executable(bred4_mac_smoke
    src/platform/mac/smoke/main.swift
    src/platform/mac/mac_vmem.c)
  target_include_directories(bred4_mac_smoke PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/mac/bridging)
  target_link_libraries(bred4_mac_smoke PRIVATE bred4_core)
  set_property(TARGET bred4_mac_smoke PROPERTY JOB_POOL_LINK bred4_swift_link)

  set(BRED4_MAC_TEST_SOURCES
    tests/mac_harness.swift
    tests/mac_perf.swift
    src/platform/mac/app/DropListSheet.swift
    src/platform/mac/app/FileDropView.swift
    src/platform/mac/app/MacSession.swift
    src/platform/mac/app/MacLog.swift
    src/platform/mac/app/MruStore.swift
    src/platform/mac/app/PathBrief.swift
    src/platform/mac/app/SettingsStore.swift
    src/platform/mac/edit/EditView.swift
    src/platform/mac/edit/EditView+Debug.swift
    src/platform/mac/edit/StatusBarView.swift
    src/platform/mac/io/DocLoader.swift
    src/platform/mac/io/DropBatchPolicy.swift
    src/platform/mac/io/FileDropPolicy.swift
    src/platform/mac/io/FileErrors.swift
    src/platform/mac/io/FileState.swift
    src/platform/mac/io/FileWriter.swift
    src/platform/mac/io/DiskPolicy.swift
    src/platform/mac/io/SaveBomPolicy.swift
    src/platform/mac/io/QuitPolicy.swift
    src/platform/mac/io/RecoveryStore.swift
    src/platform/mac/io/RestorePolicy.swift
    src/platform/mac/io/StartupPathPolicy.swift
    src/platform/mac/edit/EditState.swift
    src/platform/mac/edit/EditState+Movement.swift
    src/platform/mac/edit/EditState+Editing.swift
    src/platform/mac/edit/EditState+Clipboard.swift
    src/platform/mac/edit/EditState+Block.swift
    src/platform/mac/edit/EditState+History.swift
    src/platform/mac/edit/EditState+Persist.swift
    src/platform/mac/edit/EditState+Composition.swift
    src/platform/mac/edit/EditGeometry.swift
    src/platform/mac/edit/FindController.swift
    src/platform/mac/render/GridMetrics.swift
    src/platform/mac/render/RowSource.swift
    src/platform/mac/render/RowCache.swift
    src/platform/mac/render/CoreTextGrid.swift
    src/platform/mac/render/RowPainter.swift
    src/platform/mac/print/PrintGeometry.swift
    src/platform/mac/print/PrintPainter.swift
    src/platform/mac/print/PrintJob.swift
    src/platform/mac/print/PrintView.swift
    src/platform/mac/print/PrintAccessoryController.swift
    src/platform/mac/mac_vmem.c
    tests/posix_vmem.c)

  function(bred4_add_test_mac name)
    cmake_parse_arguments(ARG "PROD" "" "" ${ARGN})
    add_executable(${name} tests/${name}.swift ${BRED4_MAC_TEST_SOURCES})
    target_include_directories(${name} PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/src
      ${CMAKE_CURRENT_SOURCE_DIR}/tests
      ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/mac/bridging)
    if (ARG_PROD)
      target_link_libraries(${name} PRIVATE bred4_glyphs)
    else()
      target_link_libraries(${name} PRIVATE bred4_glyphs_test)
    endif()
    set_property(TARGET ${name} PROPERTY JOB_POOL_LINK bred4_swift_link)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 120 LABELS "fast;core")
  endfunction()

  bred4_add_test_mac(test_render_mac)
  bred4_add_test_mac(test_print_mac)
  bred4_add_test_mac(test_print_accessory_mac)
  bred4_add_test_mac(test_edit_mac)
  bred4_add_test_mac(test_session_mac)
  bred4_add_test_mac(test_file_errors_mac)
  bred4_add_test_mac(test_find_mac)
  bred4_add_test_mac(test_view_mac)
  bred4_add_test_mac(test_monkey_mac)
  bred4_add_test_mac(test_recovery_mac)
  bred4_add_test_mac(test_perf_mac PROD)

  # Perf budgets are asserted only in the perf pass (mirrors the Win32
  # BRED4_STRICT_TIMING entries); the fast pass above prints the baseline.
  add_test(NAME test_perf_mac_strict COMMAND test_perf_mac)
  set_tests_properties(test_perf_mac_strict PROPERTIES
    TIMEOUT 300 LABELS perf ENVIRONMENT "BRED4_STRICT_TIMING=1")

  add_test(NAME bred4_mac_smoke COMMAND bred4_mac_smoke)
  set_tests_properties(bred4_mac_smoke PROPERTIES TIMEOUT 60
                                             LABELS "fast;core")
endif()

# Tier-A tables are generated once and checked in; this target refreshes them.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_custom_target(gen_lex_vm
    COMMAND ${Python3_EXECUTABLE} -I
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_lex_vm.py --all
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Regenerating tier-A (VM) tables")
  add_custom_target(gen_lang_table
    COMMAND ${Python3_EXECUTABLE} -I
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_lang_table.py
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Regenerating the language registry")
endif()

# Checked-in generator outputs and the grammar manifest must stay in
# sync with their sources. Python-only, like the gen targets above.
if(Python3_Interpreter_FOUND)
  add_test(NAME generated_tables
           COMMAND ${CMAKE_COMMAND}
                   -DPYTHON=${Python3_EXECUTABLE}
                   -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                   -DLEX_VM=0
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_generated_tables.cmake)
  set_tests_properties(generated_tables PROPERTIES TIMEOUT 120
                       LABELS "fast;policy"
                       ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")

  add_test(NAME generated_lex_vm
           COMMAND ${CMAKE_COMMAND}
                   -DPYTHON=${Python3_EXECUTABLE}
                   -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                   -DLEX_VM=1
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_generated_tables.cmake)
  set_tests_properties(generated_lex_vm PROPERTIES TIMEOUT 300
                       LABELS "slow;policy"
                       ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")

  add_test(NAME grammars_manifest
           COMMAND ${CMAKE_COMMAND}
                   -DPYTHON=${Python3_EXECUTABLE}
                   -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_grammars_manifest.cmake)
  set_tests_properties(grammars_manifest PROPERTIES TIMEOUT 60
                       LABELS "fast;policy"
                       ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
endif()

# Render-side presentation policy: display glyphs, dim flags, UTF-16
# conversion, print row clusters. Plain C with core headers; no Win32 or
# DirectWrite.
add_library(bred4_glyphs STATIC
  src/core/brd_glyphs.c
  src/core/brd_print_row.c)
target_link_libraries(bred4_glyphs PUBLIC bred4_core)
bred4_warnings_as_errors(bred4_glyphs)

add_library(bred4_glyphs_test STATIC
  src/core/brd_glyphs.c
  src/core/brd_print_row.c)
target_link_libraries(bred4_glyphs_test PUBLIC bred4_core_test)
bred4_warnings_as_errors(bred4_glyphs_test)

# ?????? platform object libraries (shared by the app and every test) ??????????????????

if (WIN32)

# The Win32 file layer clones the target DACL onto the save temp and the
# in-place safety copy (GetNamedSecurityInfoW); every Win32 target that links
# win_file_io.c needs advapi32.
link_libraries(advapi32)

set(BRED4_EDIT_SOURCES
  src/platform/win32/win_edit_view.c
  src/platform/win32/win_edit_edit.c
  src/platform/win32/win_edit_clipboard.c
  src/platform/win32/win_edit_input.c
  src/platform/win32/win_edit_ctl.c
  src/platform/win32/win_ui.c
  src/platform/win32/win_split.c
)
set(BRED4_RENDER_SOURCES
  src/platform/win32/render/win_edit_renderer_d2d.c
  src/platform/win32/render/win_theme.c
  src/platform/win32/d2d_com/win_d2d_wrap.cpp
)
set(BRED4_TOAST_SOURCES src/platform/win32/win_toast.c)
set(BRED4_LOG_SOURCES src/platform/win32/win_log.c)

add_library(bred4_edit_objs OBJECT ${BRED4_EDIT_SOURCES})
target_include_directories(bred4_edit_objs PUBLIC src)
bred4_warnings_as_errors(bred4_edit_objs)

add_library(bred4_render_objs OBJECT ${BRED4_RENDER_SOURCES})
target_include_directories(bred4_render_objs PUBLIC src)
bred4_warnings_as_errors(bred4_render_objs)

add_library(bred4_render_diag_objs OBJECT ${BRED4_RENDER_SOURCES})
target_include_directories(bred4_render_diag_objs PUBLIC src)
target_compile_definitions(bred4_render_diag_objs PRIVATE
  BRED4_RENDER_DIAGNOSTICS)
bred4_warnings_as_errors(bred4_render_diag_objs)

# Print machine (slice 2): D2D command-list pages over the shared glyph
# engine, no WinRT. Lex spans moved to core (brd_print_spans.c) so the
# mac painter shares the same collector. The WinRT print frontend
# (slice 3) is a separate object library; render tests never link print
# objects.
add_library(bred4_print_objs OBJECT
  src/platform/win32/d2d_com/win_d2d_print.cpp)
target_include_directories(bred4_print_objs PUBLIC src)
bred4_warnings_as_errors(bred4_print_objs)

add_library(bred4_print_fe_objs OBJECT
  src/platform/win32/win_print.c
  src/platform/win32/win_print.cpp)
target_include_directories(bred4_print_fe_objs PUBLIC src)
bred4_warnings_as_errors(bred4_print_fe_objs)

# Win7 print backend (GDI): canvas, page painter and the job loop, all
# free of windows, toasts and printers, so tests link the library as is.
# The session (win_print_gdi.c, the print window) is compiled into the
# app directly. Base Win7 defines and no Direct2D or WinRT headers keep
# the backend loading on Windows 7 (tests/check_print_gdi_policy.cmake).
add_library(bred4_print_gdi_objs OBJECT
  src/platform/win32/win_gdi_canvas.c
  src/platform/win32/win_gdi_page.c
  src/platform/win32/win_print_gdi_job.c
  src/platform/win32/win_print_gdi_handoff.c)
target_include_directories(bred4_print_gdi_objs PUBLIC src)
bred4_warnings_as_errors(bred4_print_gdi_objs)

# Chrome palette shared by the app and the custom-painted test targets.
add_library(bred4_chrome_objs OBJECT src/platform/win32/win_chrome.c)
target_include_directories(bred4_chrome_objs PUBLIC src)
bred4_warnings_as_errors(bred4_chrome_objs)

add_library(bred4_toast_objs OBJECT ${BRED4_TOAST_SOURCES})
target_include_directories(bred4_toast_objs PUBLIC src)
bred4_warnings_as_errors(bred4_toast_objs)

add_library(bred4_toast_test_objs OBJECT ${BRED4_TOAST_SOURCES})
target_include_directories(bred4_toast_test_objs PUBLIC src)
target_compile_definitions(bred4_toast_test_objs PRIVATE WIN_TOAST_TEST)
bred4_warnings_as_errors(bred4_toast_test_objs)

add_library(bred4_log_objs OBJECT ${BRED4_LOG_SOURCES})
target_include_directories(bred4_log_objs PUBLIC src)
bred4_warnings_as_errors(bred4_log_objs)

add_library(bred4_log_test_objs OBJECT ${BRED4_LOG_SOURCES})
target_include_directories(bred4_log_test_objs PUBLIC src)
target_compile_definitions(bred4_log_test_objs PRIVATE WIN_LOG_TEST)
bred4_warnings_as_errors(bred4_log_test_objs)

# ?????? darkmodelib (vendored 0.77.0, MPL-2.0): dark chrome ?????????????????????????????????????????????
# /W0: upstream code is not held to the project's /W4 /WX bar.
add_library(bred4_darkmodelib STATIC
  third_party/darkmodelib/src/Darkmodelib.cpp
  third_party/darkmodelib/src/DmlibColor.cpp
  third_party/darkmodelib/src/DmlibDpi.cpp
  third_party/darkmodelib/src/DmlibHook.cpp
  third_party/darkmodelib/src/DmlibIni.cpp
  third_party/darkmodelib/src/DmlibPaintHelper.cpp
  third_party/darkmodelib/src/DmlibSubclass.cpp
  third_party/darkmodelib/src/DmlibSubclassControl.cpp
  third_party/darkmodelib/src/DmlibSubclassWindow.cpp
  third_party/darkmodelib/src/DmlibWinApi.cpp)
target_include_directories(bred4_darkmodelib
  SYSTEM PUBLIC third_party/darkmodelib/include
  PRIVATE third_party/darkmodelib/src)
target_compile_features(bred4_darkmodelib PRIVATE cxx_std_20)
target_compile_definitions(bred4_darkmodelib PRIVATE
  _DARKMODELIB_NO_INI_CONFIG
  _DARKMODELIB_CUSTOM_MEM=0x002
  _DARKMODELIB_USE_SCROLLBAR_FIX=2
  STRICT_TYPED_ITEMIDS
  SUPPORT_UTF8
  VC_EXTRALEAN
  NOMINMAX
  WIN32_LEAN_AND_MEAN
  _CRT_SECURE_NO_WARNINGS)
target_compile_options(bred4_darkmodelib PRIVATE /W0 /utf-8)
target_link_libraries(bred4_darkmodelib PUBLIC
  dwmapi uxtheme comctl32 gdi32 shlwapi user32)

# ?????? app ????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????

# Numeric and string version for res/bred4.rc (VERSIONINFO) and the UI.
configure_file(res/bred4_version.h.in
               "${CMAKE_CURRENT_BINARY_DIR}/bred4_version.h" @ONLY)

add_executable(bred4 WIN32
  src/platform/win32/win_main.c
  src/platform/win32/win_cli.c
  src/platform/win32/win_drop_policy.c
  src/platform/win32/win_main_drop.c
  src/platform/win32/win_dlg_drop.c
  src/platform/win32/win_main_save.c
  src/platform/win32/win_elevate.c
  src/platform/win32/win_update.c
  src/platform/win32/win_update_verify.c
  src/platform/win32/win_main_menu.c
  src/platform/win32/win_main_mru.c
  src/platform/win32/win_main_recovery.c
  src/platform/win32/win_main_layout.c
  src/platform/win32/win_panes.c
  src/platform/win32/win_main_split.c
  src/platform/win32/win_toolbar.c
  src/platform/win32/win_statusbar.c
  src/platform/win32/win_session.c
  src/platform/win32/win_file_io.c
  src/platform/win32/win_doc_load.c
  src/platform/win32/win_file_type.c
  src/platform/win32/win_lex_notice.c
  src/platform/win32/win_recovery.c
  src/platform/win32/win_recovery_sched.c
  src/platform/win32/win_recovery_spawn.c
  src/platform/win32/win_mru.c
  src/platform/win32/win_state_file.c
  src/platform/win32/win_prefs.c
  src/platform/win32/win_find_store.c
  src/platform/win32/win_find.c
  src/platform/win32/win_dlg_filters.c
  src/platform/win32/win_dlg_open.c
  src/platform/win32/win_dlg_save.c
  src/platform/win32/win_dlg_system.cpp
  src/platform/win32/win_dark.cpp
  src/platform/win32/win_enc_ui.c
  src/platform/win32/win_dlg_settings.c
  src/platform/win32/win_dlg_settings_flow.c
  src/platform/win32/win_dlg_goto.c
  src/platform/win32/win_vmem.c
  src/platform/win32/win_print_gdi.c
  src/platform/win32/win_print_gdi_window.c
  $<TARGET_OBJECTS:bred4_edit_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_print_objs>
  $<TARGET_OBJECTS:bred4_print_fe_objs>
  $<TARGET_OBJECTS:bred4_print_gdi_objs>
  $<TARGET_OBJECTS:bred4_chrome_objs>
  $<TARGET_OBJECTS:bred4_toast_objs>
  $<TARGET_OBJECTS:bred4_log_objs>
  res/app.manifest
  res/bred4.rc
)
target_include_directories(bred4 PRIVATE res ${CMAKE_CURRENT_BINARY_DIR})
target_compile_definitions(bred4 PRIVATE BRED4_PRODUCT_VERSION="${PROJECT_VERSION}")
target_compile_definitions(bred4 PRIVATE
  $<$<OR:$<CONFIG:Release>,$<CONFIG:ReleaseStatic>>:BRED4_UPDATE_ENABLED=1>)
bred4_warnings_as_errors(bred4)
target_link_libraries(bred4 PRIVATE bred4_core bred4_glyphs bred4_darkmodelib
                                   comctl32 d2d1 dwrite d3d11 dxgi dxguid
                                   shell32 comdlg32 uxtheme ole32 uuid
                                   bcrypt advapi32 winhttp version)

endif()   # WIN32: GUI, platform object libraries and the app target

# ?????? tests ??????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????

enable_testing()

if (WIN32)
  set(VMEM_SRC src/platform/win32/win_vmem.c)
else()
  set(VMEM_SRC tests/posix_vmem.c)
endif()

# LeakSanitizer stays off on clang/gcc Asan runs: the core fixtures do
# not free their pools by design (established mac practice). MSVC ASan
# has no LSAN, so Windows runs need nothing here.
function(bred4_asan_test_env name)
  if (BRED4_ASAN AND NOT MSVC)
    set_tests_properties(${name} PROPERTIES
      ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  endif()
endfunction()

function(bred4_add_test name)
  add_executable(${name} tests/${name}.c ${VMEM_SRC})
  target_link_libraries(${name} PRIVATE bred4_core_test)
  target_compile_definitions(${name} PRIVATE FLO_DEBUG_MODE=2)
  bred4_warnings_as_errors(${name})
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 120 LABELS "fast;core")
  bred4_asan_test_env(${name})
endfunction()

# TTY primitive tests: core + the src/platform/tty object library.
if (NOT WIN32)
  function(bred4_add_tty_test name)
    add_executable(${name} tests/${name}.c ${ARGN} ${VMEM_SRC}
                    $<TARGET_OBJECTS:bred4_tty_test_objs>)
    target_include_directories(${name} PRIVATE src)
    target_link_libraries(${name} PRIVATE bred4_core_test bred4_glyphs_test)
    target_compile_definitions(${name} PRIVATE FLO_DEBUG_MODE=2)
    bred4_warnings_as_errors(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 120
                            LABELS "fast;core;tty")
    bred4_asan_test_env(${name})
  endfunction()

  bred4_add_tty_test(test_tty_decode)
  bred4_add_tty_test(test_tty_paint)
  bred4_add_tty_test(test_tty_clip)
  bred4_add_tty_test(test_tty_term)
  bred4_add_tty_test(test_tty_file_io)
  bred4_add_tty_test(test_tty_elevate)
  bred4_add_tty_test(test_tty_path_hist)
  bred4_add_tty_test(test_tty_theme)
  bred4_add_tty_test(test_print_tty tests/test_print_tty_font_data.c)

  # App-shell tests: the TTY objects plus the app layer (no main).
  function(bred4_add_tty_app_test name)
    add_executable(${name} tests/${name}.c ${VMEM_SRC}
                    $<TARGET_OBJECTS:bred4_tty_test_objs>
                    $<TARGET_OBJECTS:bred4_tty_app_test_objs>)
    target_include_directories(${name} PRIVATE src)
    target_link_libraries(${name} PRIVATE bred4_core_test bred4_glyphs_test)
    target_compile_definitions(${name} PRIVATE FLO_DEBUG_MODE=2)
    bred4_warnings_as_errors(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 120
                            LABELS "fast;core;tty")
    bred4_asan_test_env(${name})
  endfunction()

  bred4_add_tty_app_test(test_tty_app)
  bred4_add_tty_app_test(test_tty_prompt)
  bred4_add_tty_app_test(test_tty_recovery)
  bred4_add_tty_app_test(test_tty_scan)
endif()

bred4_add_test(test_core)
bred4_add_test(test_flo_pool)
# The shipped pool (FLO_DEBUG_MODE=0): the ordinary test core always
# runs mode 2, so these targets build flo_pool.c exactly like the
# product and cover the deterministic failure paths in every config.
add_executable(test_flo_pool_silent tests/test_flo_pool_silent.c
               src/core/flo_pool.c src/core/brd_oom.c ${VMEM_SRC})
target_include_directories(test_flo_pool_silent PRIVATE src tests)
target_compile_definitions(test_flo_pool_silent PRIVATE
  FLO_DEBUG_MODE=0 FLO_MAX_STATIC_CAP=4)
bred4_warnings_as_errors(test_flo_pool_silent)
add_test(NAME test_flo_pool_silent COMMAND test_flo_pool_silent)
set_tests_properties(test_flo_pool_silent PROPERTIES
  TIMEOUT 120 LABELS "fast;core")
bred4_asan_test_env(test_flo_pool_silent)

add_executable(test_flo_abort tests/test_flo_abort.c
               src/core/flo_pool.c src/core/brd_oom.c ${VMEM_SRC})
target_include_directories(test_flo_abort PRIVATE src tests)
target_compile_definitions(test_flo_abort PRIVATE FLO_DEBUG_MODE=0)
bred4_warnings_as_errors(test_flo_abort)
foreach(flo_abort_case double_free foreign_handle)
  add_test(NAME test_flo_abort_${flo_abort_case}
           COMMAND ${CMAKE_COMMAND}
                   -DHELPER=$<TARGET_FILE:test_flo_abort>
                   -DCASE=${flo_abort_case}
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_flo_abort.cmake)
  set_tests_properties(test_flo_abort_${flo_abort_case} PROPERTIES
    TIMEOUT 60 LABELS "fast;core")
endforeach()
bred4_add_test(test_brd_oom)
  bred4_add_test(test_brd_file)
  bred4_add_test(test_brd_sesc)
  bred4_add_test(test_brd_codepages)
  bred4_add_test(test_brd_detect)
  bred4_add_test(test_brd_file_types)
  bred4_add_test(test_brd_print)
  target_link_libraries(test_brd_print PRIVATE bred4_glyphs_test)
target_compile_definitions(test_brd_detect PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
bred4_add_test(test_brd_ini)
bred4_add_test(test_brd_view_persist)
bred4_add_test(test_brd_find_prefs)
bred4_add_test(test_brd_save)
bred4_add_test(test_brd_snapshot)
target_compile_definitions(test_brd_snapshot PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
bred4_add_test(test_brd_gap)
bred4_add_test(test_brd_history)
bred4_add_test(test_brd_doc)
add_test(NAME test_brd_doc_perf COMMAND test_brd_doc "--filter=DocPerf*"
         "--fail-on-empty")
set_tests_properties(test_brd_doc_perf PROPERTIES
  TIMEOUT 120 LABELS perf ENVIRONMENT "BRED4_STRICT_TIMING=1")
# Isolated thread run: test order in the main suite can initialize shared
# test state before the workers start and mask a race.
add_test(NAME test_brd_doc_threads COMMAND test_brd_doc "--filter=threads.*"
         "--fail-on-empty")
set_tests_properties(test_brd_doc_threads PROPERTIES
  TIMEOUT 120 LABELS "fast;core")
bred4_asan_test_env(test_brd_doc_threads)
target_compile_definitions(test_brd_doc PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
if (BRED4_TSAN)
  # glibc's thrd_create calls __pthread_create_2_1 directly, bypassing the
  # TSan interceptor; the pthread shim keeps the threaded tests instrumented.
  target_compile_definitions(test_brd_doc PRIVATE BRED4_TEST_PTHREAD_SHIM=1)
  target_compile_definitions(test_brd_oom PRIVATE BRED4_TEST_PTHREAD_SHIM=1)
endif()
add_executable(test_brd_doc_stress tests/test_brd_doc_stress.c ${VMEM_SRC})
target_link_libraries(test_brd_doc_stress PRIVATE bred4_core_test)
target_compile_definitions(test_brd_doc_stress PRIVATE
  FLO_DEBUG_MODE=2
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
bred4_warnings_as_errors(test_brd_doc_stress)
add_test(NAME test_brd_doc_stress COMMAND test_brd_doc_stress)
set_tests_properties(test_brd_doc_stress PROPERTIES
  TIMEOUT 300 LABELS "slow;core")
bred4_asan_test_env(test_brd_doc_stress)

# Deterministic edit/undo/save/reload soak (env BRED4_SOAK_ITERS/SEED).
add_executable(test_brd_soak tests/test_brd_soak.c ${VMEM_SRC})
target_link_libraries(test_brd_soak PRIVATE bred4_core_test)
target_compile_definitions(test_brd_soak PRIVATE FLO_DEBUG_MODE=2)
bred4_warnings_as_errors(test_brd_soak)
add_test(NAME test_brd_soak COMMAND test_brd_soak)
set_tests_properties(test_brd_soak PROPERTIES TIMEOUT 300 LABELS "slow;core")
bred4_asan_test_env(test_brd_soak)
bred4_add_test(test_brd_clip)
bred4_add_test(test_brd_eaw)
bred4_add_test(test_brd_width)
bred4_add_test(test_brd_cluster)
bred4_add_test(test_brd_grid)
target_compile_definitions(test_brd_grid PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
bred4_add_test(test_brd_wrap)
bred4_add_test(test_brd_view)
bred4_add_test(test_edit_state)
bred4_add_test(test_edit_replay)
target_sources(test_edit_replay PRIVATE tests/test_edit_replay_data.c
                                           tests/test_edit_replay_spikes.c)
bred4_add_test(test_brd_word)
bred4_add_test(test_brd_search)
bred4_add_test(test_brd_mru)
bred4_add_test(test_brd_update)
bred4_add_test(test_brd_lex)
bred4_add_test(test_brd_lex_a_tables)
bred4_add_test(test_brd_lex_inflate)
bred4_add_test(test_brd_lex_a)
target_compile_definitions(test_brd_lex_a PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/assets")
bred4_add_test(test_brd_lex_a_doc)
target_compile_definitions(test_brd_lex_a_doc PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/assets")
bred4_add_test(test_brd_bracket)
bred4_add_test(test_brd_diag)
target_compile_definitions(test_brd_diag PRIVATE
  BRED4_ACCEPTANCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/acceptance")

# Render presentation policy: glyph selection, UTF-16 output, dim flags.
# Plain C with core headers (no Win32), so it builds on every platform.
add_executable(test_render_glyphs tests/test_render_glyphs.c ${VMEM_SRC})
target_link_libraries(test_render_glyphs PRIVATE bred4_glyphs_test)
target_compile_definitions(test_render_glyphs PRIVATE FLO_DEBUG_MODE=2)
bred4_warnings_as_errors(test_render_glyphs)
add_test(NAME test_render_glyphs COMMAND test_render_glyphs)
set_tests_properties(test_render_glyphs PROPERTIES TIMEOUT 60 LABELS "fast;win32")
bred4_asan_test_env(test_render_glyphs)

# ?????? Win32 integration tests (GUI, D2D, clipboard, recovery) ????????????????????????????????????

if (WIN32)

# Document session: ownership of the file/document pair, the dirty rule,
# and the recovery record round-trip; no window, no HWND.
add_executable(test_session_win32 tests/test_session_win32.c
  src/platform/win32/win_session.c
  src/platform/win32/win_file_io.c
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_session_win32 PRIVATE bred4_core_test shell32 version)
bred4_warnings_as_errors(test_session_win32)
target_compile_definitions(test_session_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_session_win32 COMMAND test_session_win32)
set_tests_properties(test_session_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Shared document builder: AUTO detection vs forced encoding, BOM priority,
# max_cells and ownership.
add_executable(test_doc_load_win32 tests/test_doc_load_win32.c
  src/platform/win32/win_doc_load.c
  ${VMEM_SRC}
)
target_link_libraries(test_doc_load_win32 PRIVATE bred4_core_test)
target_compile_definitions(test_doc_load_win32 PRIVATE FLO_DEBUG_MODE=2)
bred4_warnings_as_errors(test_doc_load_win32)
add_test(NAME test_doc_load_win32 COMMAND test_doc_load_win32)
set_tests_properties(test_doc_load_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Extension -> expected encoding and BOM policy: the single table behind
# detection, the open dialog's "Detected" note and the save warnings.
add_executable(test_file_type_win32 tests/test_file_type_win32.c
  src/platform/win32/win_file_type.c
)
target_link_libraries(test_file_type_win32 PRIVATE bred4_core_test)
bred4_warnings_as_errors(test_file_type_win32)
add_test(NAME test_file_type_win32 COMMAND test_file_type_win32)
set_tests_properties(test_file_type_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Command line grammar: editor vs headless print, strict print-command
# validation, pages range syntax. Pure parsing, no windows or log.
add_executable(test_cli_win32 tests/test_cli_win32.c
  src/platform/win32/win_cli.c
)
target_include_directories(test_cli_win32 PRIVATE src)
bred4_warnings_as_errors(test_cli_win32)
add_test(NAME test_cli_win32 COMMAND test_cli_win32)
set_tests_properties(test_cli_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Multi-file drop decisions: thresholds, dedupe, the 32-file mask and the
# folder filter. Pure logic, no windows or log.
add_executable(test_win_drop_win32 tests/test_win_drop_win32.c
  src/platform/win32/win_drop_policy.c
)
target_include_directories(test_win_drop_win32 PRIVATE src)
bred4_warnings_as_errors(test_win_drop_win32)
add_test(NAME test_win_drop_win32 COMMAND test_win_drop_win32)
set_tests_properties(test_win_drop_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Open/Save filters: the shared list built from the language registry and
# the default extension handed to the dialogs.
add_executable(test_dlg_filters_win32 tests/test_dlg_filters_win32.c
  src/platform/win32/win_dlg_filters.c
  $<TARGET_OBJECTS:bred4_log_test_objs>
)
target_link_libraries(test_dlg_filters_win32 PRIVATE bred4_core_test)
bred4_warnings_as_errors(test_dlg_filters_win32)
add_test(NAME test_dlg_filters_win32 COMMAND test_dlg_filters_win32)
set_tests_properties(test_dlg_filters_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Lex availability notices: one toast per document for the size cap and the
# scanner limit.
add_executable(test_lex_notice_win32 tests/test_lex_notice_win32.c
  src/platform/win32/win_lex_notice.c
  ${VMEM_SRC}
)
target_link_libraries(test_lex_notice_win32 PRIVATE bred4_core_test)
target_compile_definitions(test_lex_notice_win32 PRIVATE FLO_DEBUG_MODE=2)
bred4_warnings_as_errors(test_lex_notice_win32)
add_test(NAME test_lex_notice_win32 COMMAND test_lex_notice_win32)
set_tests_properties(test_lex_notice_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Coerced-width integration test: real DWrite fonts through the wrap.
add_executable(test_render_win32 tests/test_render_win32.c
  $<TARGET_OBJECTS:bred4_render_diag_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_render_win32 PRIVATE bred4_core_test bred4_glyphs_test d2d1 dwrite
                                                d3d11 dxgi dxguid
                                                windowscodecs ole32)
bred4_warnings_as_errors(test_render_win32)
add_test(NAME test_render_win32 COMMAND test_render_win32)
set_tests_properties(test_render_win32 PROPERTIES
  TIMEOUT 120 LABELS "fast;win32")
# Same suite on the D3D flip target: the resize-failure/clamp case needs it.
add_test(NAME test_render_d3d_win32 COMMAND test_render_win32)
set_tests_properties(test_render_d3d_win32 PROPERTIES
  TIMEOUT 120 LABELS "fast;win32"
  ENVIRONMENT "BRED4_RENDERER=d3d")
add_test(NAME test_render_win32_perf COMMAND test_render_win32 "--filter=render.sample_minified*"
         "--fail-on-empty")
add_test(NAME test_render_win32_perf_big COMMAND test_render_win32 "--filter=render.big_file*"
         "--fail-on-empty")
set_tests_properties(test_render_win32_perf test_render_win32_perf_big PROPERTIES
  TIMEOUT 120 LABELS perf ENVIRONMENT "BRED4_STRICT_TIMING=1")
target_compile_definitions(test_render_win32 PRIVATE WIN_LOG_TEST
                                                      BRED4_RENDER_DIAGNOSTICS
                                                      BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")

# Print machine integration (slice 2): pages as command lists over the
# shared glyph engine, jobs against the in-memory package target; real
# DWrite/D2D/D3D11, no windows, no dialogs.
add_executable(test_print_win32 tests/test_print_win32.c ${VMEM_SRC}
  $<TARGET_OBJECTS:bred4_print_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
)
target_link_libraries(test_print_win32 PRIVATE
  bred4_core_test bred4_glyphs_test
  d2d1 dwrite d3d11 dxgi dxguid windowscodecs ole32 uuid)
bred4_warnings_as_errors(test_print_win32)
target_compile_definitions(test_print_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_print_win32 COMMAND test_print_win32)
set_tests_properties(test_print_win32 PROPERTIES
  TIMEOUT 120 SKIP_RETURN_CODE 77 LABELS "fast;win32")

# Win7 GDI print backend: the text sanitizer, the canvas, the page
# painter and the job loop on memory DCs over DIB sections, no windows
# or printers; the dispatcher routes to counting backends. The D2D
# print machine is linked for the cross-check of one document.
add_executable(test_print_gdi_win32 tests/test_print_gdi_win32.c
  src/platform/win32/win_print.c ${VMEM_SRC}
  $<TARGET_OBJECTS:bred4_print_gdi_objs>
  $<TARGET_OBJECTS:bred4_print_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>)
target_include_directories(test_print_gdi_win32 PRIVATE src)
target_link_libraries(test_print_gdi_win32 PRIVATE
  bred4_core_test bred4_glyphs_test gdi32 user32
  d2d1 dwrite d3d11 dxgi dxguid windowscodecs ole32 uuid)
bred4_warnings_as_errors(test_print_gdi_win32)
target_compile_definitions(test_print_gdi_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_print_gdi_win32 COMMAND test_print_gdi_win32)
set_tests_properties(test_print_gdi_win32 PROPERTIES
  TIMEOUT 120 SKIP_RETURN_CODE 77 LABELS "fast;win32")

# Edit-control integration: real Bred4EditCtrl driven by SendMessage.
add_executable(test_edit_win32 tests/test_edit_win32.c
  src/platform/win32/win_statusbar.c
  src/platform/win32/win_enc_ui.c
  $<TARGET_OBJECTS:bred4_edit_objs>
  $<TARGET_OBJECTS:bred4_chrome_objs>
  $<TARGET_OBJECTS:bred4_toast_test_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_edit_win32 PRIVATE bred4_core_test bred4_glyphs_test
                                             d2d1 dwrite d3d11 dxgi dxguid
                                             comctl32)
bred4_warnings_as_errors(test_edit_win32)
add_test(NAME test_edit_win32 COMMAND test_edit_win32)
set_tests_properties(test_edit_win32 PROPERTIES
  TIMEOUT 120 LABELS "fast;win32")
add_test(NAME test_edit_win32_perf COMMAND test_edit_win32 "--filter=Edit.Mega*"
         "--fail-on-empty")
set_tests_properties(test_edit_win32_perf PROPERTIES
  TIMEOUT 120 LABELS perf ENVIRONMENT "BRED4_STRICT_TIMING=1")
target_compile_definitions(test_edit_win32 PRIVATE WIN_LOG_TEST WIN_TOAST_TEST
                                                   BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")

# Deterministic keyboard matrix: every input over document x selection
# shapes, undo/redo, hotkey-table equivalence and an invariant sweep.
add_executable(test_edit_matrix_win32 tests/test_edit_matrix_win32.c
  $<TARGET_OBJECTS:bred4_edit_objs>
  $<TARGET_OBJECTS:bred4_chrome_objs>
  $<TARGET_OBJECTS:bred4_toast_test_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_edit_matrix_win32 PRIVATE bred4_core_test bred4_glyphs_test d2d1 dwrite d3d11 dxgi dxguid)
bred4_warnings_as_errors(test_edit_matrix_win32)
add_test(NAME test_edit_matrix_win32 COMMAND test_edit_matrix_win32)
set_tests_properties(test_edit_matrix_win32 PROPERTIES
  TIMEOUT 120 LABELS "fast;win32")
target_compile_definitions(test_edit_matrix_win32 PRIVATE WIN_LOG_TEST WIN_TOAST_TEST)

# Monkey test: random op storm over assets/lex/programming/sample_lang_jp.hx,
# full-undo 1:1 check.
add_executable(test_monkey_win32 tests/test_monkey_win32.c
  tests/monkey_common.c
  $<TARGET_OBJECTS:bred4_edit_objs>
  $<TARGET_OBJECTS:bred4_chrome_objs>
  $<TARGET_OBJECTS:bred4_toast_test_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_monkey_win32 PRIVATE bred4_core_test bred4_glyphs_test d2d1 dwrite d3d11 dxgi dxguid)
bred4_warnings_as_errors(test_monkey_win32)
target_compile_definitions(test_monkey_win32 PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
add_test(NAME test_monkey_win32 COMMAND test_monkey_win32)
set_tests_properties(test_monkey_win32 PROPERTIES TIMEOUT 120 LABELS "fast;win32")
target_compile_definitions(test_monkey_win32 PRIVATE WIN_LOG_TEST WIN_TOAST_TEST)

# Split monkey: two panes on one document, pane flips and sibling
# hide/show; same op stream invariants plus cross-pane consistency.
add_executable(test_monkey_split_win32 tests/test_monkey_split_win32.c
  tests/monkey_common.c
  $<TARGET_OBJECTS:bred4_edit_objs>
  $<TARGET_OBJECTS:bred4_chrome_objs>
  $<TARGET_OBJECTS:bred4_toast_test_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_monkey_split_win32 PRIVATE bred4_core_test bred4_glyphs_test d2d1 dwrite d3d11 dxgi dxguid)
bred4_warnings_as_errors(test_monkey_split_win32)
target_compile_definitions(test_monkey_split_win32 PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
add_test(NAME test_monkey_split_win32 COMMAND test_monkey_split_win32)
set_tests_properties(test_monkey_split_win32 PROPERTIES
  TIMEOUT 120 LABELS "fast;win32")
target_compile_definitions(test_monkey_split_win32 PRIVATE WIN_LOG_TEST WIN_TOAST_TEST)

# Block/paste monkey: explicit BLOCK rectangles, block edits, Tab/Shift+Tab
# and paste with indentation conversion; same byte-exact undo round trip.
add_executable(test_monkey_block_win32 tests/test_monkey_block_win32.c
  tests/monkey_common.c
  $<TARGET_OBJECTS:bred4_edit_objs>
  $<TARGET_OBJECTS:bred4_chrome_objs>
  $<TARGET_OBJECTS:bred4_toast_test_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_monkey_block_win32 PRIVATE bred4_core_test bred4_glyphs_test d2d1 dwrite d3d11 dxgi dxguid)
bred4_warnings_as_errors(test_monkey_block_win32)
target_compile_definitions(test_monkey_block_win32 PRIVATE
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
add_test(NAME test_monkey_block_win32 COMMAND test_monkey_block_win32)
set_tests_properties(test_monkey_block_win32 PROPERTIES
  TIMEOUT 120 LABELS "fast;win32")
target_compile_definitions(test_monkey_block_win32 PRIVATE WIN_LOG_TEST WIN_TOAST_TEST)

# Recovery container: write/claim/peek/load/unclaim, path canonicalization,
# cleanup of stale/invalid files (own temp directory via env override).
add_executable(test_recovery_win32 tests/test_recovery_win32.c
  src/platform/win32/win_recovery.c
  src/platform/win32/win_recovery_sched.c
  src/platform/win32/win_recovery_spawn.c
  src/platform/win32/win_file_io.c
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_recovery_win32 PRIVATE bred4_core_test shell32 version)
bred4_warnings_as_errors(test_recovery_win32)
target_compile_definitions(test_recovery_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_recovery_win32 COMMAND test_recovery_win32)
set_tests_properties(test_recovery_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")
# The wall-clock guards in the fast run only print; the perf pass asserts them.
add_test(NAME test_recovery_win32_perf COMMAND test_recovery_win32)
set_tests_properties(test_recovery_win32_perf PROPERTIES TIMEOUT 120
  LABELS perf ENVIRONMENT "BRED4_STRICT_TIMING=1")

# MRU store: settings-file round-trip, merge between instances, media
# filtering without touching the network (own temp directory via env).
add_executable(test_mru_win32 tests/test_mru_win32.c
  src/platform/win32/win_mru.c
  src/platform/win32/win_state_file.c
  src/platform/win32/win_file_io.c
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_mru_win32 PRIVATE bred4_core_test shell32 version)
bred4_warnings_as_errors(test_mru_win32)
target_compile_definitions(test_mru_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_mru_win32 COMMAND test_mru_win32)
set_tests_properties(test_mru_win32 PROPERTIES TIMEOUT 60 LABELS "fast;win32")
add_test(NAME test_mru_win32_perf COMMAND test_mru_win32)
set_tests_properties(test_mru_win32_perf PROPERTIES TIMEOUT 120
  LABELS perf ENVIRONMENT "BRED4_STRICT_TIMING=1")

# Application preferences: settings.ini round-trip and field-level merge.
add_executable(test_prefs_win32 tests/test_prefs_win32.c
  src/platform/win32/win_prefs.c
  src/platform/win32/win_dlg_settings.c
  src/platform/win32/win_dlg_settings_flow.c
  src/platform/win32/render/win_theme.c
  src/platform/win32/win_split.c
  src/platform/win32/win_state_file.c
  src/platform/win32/win_file_io.c
  $<TARGET_OBJECTS:bred4_chrome_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_prefs_win32 PRIVATE bred4_core_test shell32 version)
target_include_directories(test_prefs_win32 PRIVATE res)
bred4_warnings_as_errors(test_prefs_win32)
target_compile_definitions(test_prefs_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_prefs_win32 COMMAND test_prefs_win32)
set_tests_properties(test_prefs_win32 PROPERTIES TIMEOUT 60 LABELS "fast;win32")

# Split ratio policy: limits, pixel minimum and half/permille conversion.
add_executable(test_split_win32 tests/test_split_win32.c
  src/platform/win32/win_split.c
  ${VMEM_SRC}
)
target_link_libraries(test_split_win32 PRIVATE bred4_core_test)
bred4_warnings_as_errors(test_split_win32)
add_test(NAME test_split_win32 COMMAND test_split_win32)
set_tests_properties(test_split_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Editor pane promotion policy at startup.
add_executable(test_panes_win32 tests/test_panes_win32.c
  src/platform/win32/win_panes.c
)
target_link_libraries(test_panes_win32 PRIVATE bred4_core_test)
bred4_warnings_as_errors(test_panes_win32)
add_test(NAME test_panes_win32 COMMAND test_panes_win32)
set_tests_properties(test_panes_win32 PROPERTIES TIMEOUT 30 LABELS "fast;win32")

# Find history: find.ini round-trip and cross-instance merge.
add_executable(test_find_store_win32 tests/test_find_store_win32.c
  src/platform/win32/win_find_store.c
  src/platform/win32/win_state_file.c
  src/platform/win32/win_file_io.c
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_find_store_win32 PRIVATE bred4_core_test shell32 version)
bred4_warnings_as_errors(test_find_store_win32)
target_compile_definitions(test_find_store_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_find_store_win32 COMMAND test_find_store_win32)
set_tests_properties(test_find_store_win32 PROPERTIES TIMEOUT 60 LABELS "fast;win32")

# Find widget: the real widget over real panes, driven through its test
# seams; the frame-owned globals are defined by the test itself.
add_executable(test_find_win32 tests/test_find_win32.c
  src/platform/win32/win_find.c
  $<TARGET_OBJECTS:bred4_edit_objs>
  $<TARGET_OBJECTS:bred4_chrome_objs>
  $<TARGET_OBJECTS:bred4_toast_test_objs>
  $<TARGET_OBJECTS:bred4_render_objs>
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_find_win32 PRIVATE bred4_core_test bred4_glyphs_test d2d1
                                               dwrite d3d11 dxgi dxguid
                                               shell32 comctl32
                                               uxtheme)
bred4_warnings_as_errors(test_find_win32)
target_compile_definitions(test_find_win32 PRIVATE WIN_LOG_TEST WIN_TOAST_TEST)
add_test(NAME test_find_win32 COMMAND test_find_win32)
set_tests_properties(test_find_win32 PROPERTIES TIMEOUT 120 LABELS "fast;win32")

# Atomic save: ReplaceFileW keeps the old file object's streams (MOTW) and
# creation time, hard-linked targets fall back to an in-place write, and a
# failed save leaves the original bytes intact.
add_executable(test_file_io_win32 tests/test_file_io_win32.c
  src/platform/win32/win_file_io.c
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_file_io_win32 PRIVATE bred4_core_test shell32 version)
bred4_warnings_as_errors(test_file_io_win32)
target_compile_definitions(test_file_io_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_file_io_win32 COMMAND test_file_io_win32)
set_tests_properties(test_file_io_win32 PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77 LABELS "fast;win32")

# Elevated save: protocol framing, SHA-256, path validation, identity and
# verified handle write. No UAC/pipe server is started by these tests.
add_executable(test_elevate_win32 tests/test_elevate_win32.c
  src/platform/win32/win_elevate.c
  src/platform/win32/win_file_io.c
  src/platform/win32/win_update_verify.c
  $<TARGET_OBJECTS:bred4_log_test_objs>
  ${VMEM_SRC}
)
target_link_libraries(test_elevate_win32 PRIVATE bred4_core_test
                                                   shell32 bcrypt advapi32
                                                   user32 ole32 version)
bred4_warnings_as_errors(test_elevate_win32)
target_compile_definitions(test_elevate_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_elevate_win32 COMMAND test_elevate_win32)
set_tests_properties(test_elevate_win32 PROPERTIES TIMEOUT 60 LABELS "fast;win32")

# Win log file path override, rotation and quiet-off behavior. The target
# compiles the app branch (no WIN_LOG_TEST) with a small rotation cap.
add_executable(test_win_log_win32 tests/test_win_log_win32.c
  src/platform/win32/win_log.c
  src/platform/win32/win_file_io.c
  ${VMEM_SRC}
)
target_link_libraries(test_win_log_win32 PRIVATE bred4_core_test shell32 version)
bred4_warnings_as_errors(test_win_log_win32)
target_compile_definitions(test_win_log_win32 PRIVATE WIN_LOG_MAX_BYTES=256)
foreach(_mode override off unicode rotation)
  add_test(NAME test_win_log_${_mode}
           COMMAND test_win_log_win32 ${_mode})
  set_tests_properties(test_win_log_${_mode} PROPERTIES
    TIMEOUT 30 LABELS "fast;win32")
endforeach()

# Toolbar: theme/DPI updates rebuild the image list in place; the control
# handle and its buttons must survive.
add_executable(test_toolbar_win32 tests/test_toolbar_win32.c
  tests/test_toolbar_win32.rc
  src/platform/win32/win_toolbar.c
  $<TARGET_OBJECTS:bred4_log_test_objs>)
target_include_directories(test_toolbar_win32 PRIVATE src tests res)
target_link_libraries(test_toolbar_win32 PRIVATE
  bred4_core_test comctl32 user32 gdi32 shlwapi)
bred4_warnings_as_errors(test_toolbar_win32)
target_compile_definitions(test_toolbar_win32 PRIVATE WIN_LOG_TEST)
add_test(NAME test_toolbar_win32 COMMAND test_toolbar_win32)
set_tests_properties(test_toolbar_win32 PROPERTIES TIMEOUT 60 LABELS "fast;win32")

endif()   # WIN32: GUI integration tests

add_test(NAME core_pure
         COMMAND ${CMAKE_COMMAND}
                 -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_core_pure.cmake)
set_tests_properties(core_pure PROPERTIES TIMEOUT 60 LABELS "fast;policy")

# Filesystem-access policy: no direct FS calls outside the modules that
# own file I/O and the documented hot-path exceptions.
add_test(NAME fs_policy
         COMMAND ${CMAKE_COMMAND}
                 -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_fs_policy.cmake)
set_tests_properties(fs_policy PROPERTIES TIMEOUT 60 LABELS "fast;policy")

# Document-swap policy: panes are detached before the session frees the
# outgoing document, so no pane can draw or touch a freed BrdDoc.
add_test(NAME doc_swap_policy
         COMMAND ${CMAKE_COMMAND}
                 -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_doc_swap_policy.cmake)
set_tests_properties(doc_swap_policy PROPERTIES TIMEOUT 60 LABELS "fast;policy")

# Core layer policy: a new upward include (foundation -> document/edit)
# must be reviewed and added to the baseline in the script.
add_test(NAME core_layers
         COMMAND ${CMAKE_COMMAND}
                 -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_core_layers.cmake)
set_tests_properties(core_layers PROPERTIES TIMEOUT 60 LABELS "fast;policy")

# Win7 print backend policy: no stock DC brush/pen and no Direct2D or
# WinRT in the GDI print modules (they must keep loading on Windows 7).
add_test(NAME print_gdi_policy
         COMMAND ${CMAKE_COMMAND}
                 -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_print_gdi_policy.cmake)
set_tests_properties(print_gdi_policy PROPERTIES TIMEOUT 60 LABELS "fast;policy")

if (WIN32)
  # Win10+ print frontend policy: the exe must carry no static WinRT or
  # combase imports (both are resolved at runtime in win_print.cpp), so
  # it keeps loading on Windows 7.
  get_filename_component(_bred4_dumpbin_dir "${CMAKE_LINKER}" DIRECTORY)
  add_test(NAME print_winrt_imports
           COMMAND ${CMAKE_COMMAND}
                   "-DBRED4_EXE=$<TARGET_FILE:bred4>"
                   "-DDUMPBIN=${_bred4_dumpbin_dir}/dumpbin.exe"
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_winrt_imports.cmake)
  set_tests_properties(print_winrt_imports PROPERTIES TIMEOUT 60
                       LABELS "fast;policy")
endif()

if (APPLE)
  # The same policy for the mac Swift layer: reads, writes and the file
  # panels are confined to their owner modules. The script scans sources,
  # so it runs whenever the mac tree is configured, not only with Swift.
  add_test(NAME fs_policy_mac
           COMMAND ${CMAKE_COMMAND}
                   -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_fs_policy_mac.cmake)
  set_tests_properties(fs_policy_mac PROPERTIES TIMEOUT 60 LABELS "fast;policy")
endif()

if (NOT WIN32)
  # The same policy for the TTY layer: every filesystem call lives in
  # tty_file_io.c.
  add_test(NAME fs_policy_tty
           COMMAND ${CMAKE_COMMAND}
                   -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_fs_policy_tty.cmake)
  set_tests_properties(fs_policy_tty PROPERTIES TIMEOUT 60
                       LABELS "fast;policy")
  add_test(NAME tty_rpath
           COMMAND ${CMAKE_COMMAND}
                   -DBRED4_BINARY=$<TARGET_FILE:bred4_tty>
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_tty_rpath.cmake)
  set_tests_properties(tty_rpath PROPERTIES TIMEOUT 60
                       LABELS "fast;policy")
endif()

# Desktop hermeticity: tests must use the win_edit/win_find seams instead of
# real focus, keyboard-state or user-setting APIs.
add_test(NAME test_hermetic
         COMMAND ${CMAKE_COMMAND}
                 -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_test_hermetic.cmake)
set_tests_properties(test_hermetic PROPERTIES TIMEOUT 60 LABELS "fast;policy")

# Release body updater notes: the publish step's body must keep a non-empty
# bred4:update-notes section so the in-app updater can show release notes.
add_test(NAME release_notes
         COMMAND ${CMAKE_COMMAND}
                 "-DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_release_notes.cmake)
set_tests_properties(release_notes PROPERTIES TIMEOUT 30 LABELS "fast;policy")

# The policy scripts themselves: each rule must fail on a violating fake
# tree and pass on the sanctioned form, so a broken regex or glob cannot
# silently turn a policy green.
add_test(NAME policy_selftest
         COMMAND ${CMAKE_COMMAND}
                 -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_policy_selftest.cmake)
set_tests_properties(policy_selftest PROPERTIES TIMEOUT 120 LABELS "fast;policy")

# ?????? bench (separate binary, not in ctest) ???????????????????????????????????????????????????????????????????????????????????????

add_executable(bred4_bench tests/bench_flo_pool.c ${VMEM_SRC})
target_link_libraries(bred4_bench PRIVATE bred4_core)
target_compile_definitions(bred4_bench PRIVATE FLO_DEBUG_MODE=0)

# Search/replace timings on the 2.3-MB minified asset and a 10-MB document.
add_executable(bench_search tests/bench_search.c ${VMEM_SRC})
target_link_libraries(bench_search PRIVATE bred4_core)
if (UNIX AND NOT APPLE)
  # ubench.h uses sqrt; only Linux needs the explicit libm.
  target_link_libraries(bred4_bench PRIVATE m)
  target_link_libraries(bench_search PRIVATE m)
endif()
target_compile_definitions(bench_search PRIVATE FLO_DEBUG_MODE=0
  BRED4_TEST_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")

# A'-plan cost probes (not in ctest): defrag/second-pass, gap/lines/payload
# growth, and document-level defrag counters. The pool probe includes
# flo_pool.c for FloHeader/FloPool internals, so it must not link core.
add_executable(probe_pool_prepare EXCLUDE_FROM_ALL
  tests/probe_pool_prepare.c src/core/brd_gap.c src/core/brd_alloc.c
  src/core/brd_oom.c ${VMEM_SRC})
target_include_directories(probe_pool_prepare PRIVATE src src/core tests)
target_compile_definitions(probe_pool_prepare PRIVATE FLO_DEBUG_MODE=0)

add_executable(probe_pool_prepare_dbg EXCLUDE_FROM_ALL
  tests/probe_pool_prepare.c src/core/brd_gap.c src/core/brd_alloc.c
  src/core/brd_oom.c ${VMEM_SRC})
target_include_directories(probe_pool_prepare_dbg PRIVATE src src/core tests)
target_compile_definitions(probe_pool_prepare_dbg PRIVATE FLO_DEBUG_MODE=2)

add_executable(probe_doc_pool EXCLUDE_FROM_ALL
  tests/probe_doc_pool.c ${VMEM_SRC})
target_link_libraries(probe_doc_pool PRIVATE bred4_core)

if (WIN32)
  add_executable(bench_decode_mem_win32 tests/bench_decode_mem_win32.c ${VMEM_SRC})
  target_link_libraries(bench_decode_mem_win32 PRIVATE bred4_core psapi)
  target_compile_definitions(bench_decode_mem_win32 PRIVATE FLO_DEBUG_MODE=0)

  # Tier-A open/scan timings for 10-MB JSON/Markdown documents.
  add_executable(bench_lex tests/bench_lex.c ${VMEM_SRC})
  target_link_libraries(bench_lex PRIVATE bred4_core psapi)
  target_compile_definitions(bench_lex PRIVATE FLO_DEBUG_MODE=0)
endif()

# The ASan runtime DLL sits next to cl.exe; copy it next to the binaries so
# ctest can be started from a shell without vcvars.
if (BRED4_ASAN AND MSVC)
  get_filename_component(_msvc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  file(GLOB _asan_dlls "${_msvc_bin}/clang_rt.asan_*dynamic-x86_64.dll")
  if (_asan_dlls)
    add_custom_target(asan_runtime ALL
      COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_asan_dlls}
              "${CMAKE_BINARY_DIR}"
      COMMENT "Copying the ASan runtime next to the binaries")
  else()
    message(WARNING "BRED4_ASAN: no clang_rt.asan_*dynamic DLL next to cl.exe")
  endif()
endif()

# ?????? install ???????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????????
# br4 is self-contained: settings live in ${XDG_CONFIG_HOME:-~/.config}
# /bred4, no assets are needed at runtime. GUI targets ship through
# their own platform flows.
if (NOT WIN32)
  include(GNUInstallDirs)
  install(TARGETS bred4_tty RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
