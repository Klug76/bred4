cmake_minimum_required(VERSION 3.28)
project(bred4 C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_compile_definitions(_WIN32_WINNT=0x0601 WINVER=0x0601 NTDDI_VERSION=0x06010000 UNICODE _UNICODE)
add_compile_options(/W4 /utf-8)

# ── core: portable C17, no windows.h (enforced by the core_pure test) ──

add_library(bred4_core STATIC
  src/core/flo_pool.c
  src/core/brd_file.c
  src/core/brd_wtf8.c
  src/core/brd_gap.c
  src/core/brd_history.c
  src/core/brd_doc.c
)
target_include_directories(bred4_core PUBLIC src)

# ── app ────────────────────────────────────────────────────────────────

add_executable(bred4 WIN32
  src/platform/win32/win_main.c
  src/wrap/win_d2d_wrap.cpp
  res/app.manifest
)
target_link_libraries(bred4 PRIVATE comctl32)

# ── tests ──────────────────────────────────────────────────────────────

enable_testing()

if (WIN32)
  set(VMEM_SRC src/platform/win32/win_vmem.c)
else()
  set(VMEM_SRC tests/posix_vmem.c)
endif()

function(bred4_add_test name)
  add_executable(${name} tests/${name}.c ${VMEM_SRC})
  target_link_libraries(${name} PRIVATE bred4_core)
  target_compile_definitions(${name} PRIVATE FLO_DEBUG_MODE=2)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

bred4_add_test(test_core)
bred4_add_test(test_flo_pool)
bred4_add_test(test_brd_file)
bred4_add_test(test_brd_wtf8)
bred4_add_test(test_brd_gap)
bred4_add_test(test_brd_history)
bred4_add_test(test_brd_doc)

add_test(NAME core_pure
         COMMAND ${CMAKE_COMMAND}
                 -DBRED4_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_core_pure.cmake)

# ── bench (separate binary, not in ctest) ─────────────────────────────

add_executable(bred4_bench tests/bench_flo_pool.c ${VMEM_SRC})
target_link_libraries(bred4_bench PRIVATE bred4_core)
target_compile_definitions(bred4_bench PRIVATE FLO_DEBUG_MODE=0)
