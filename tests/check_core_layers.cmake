# core_layers.cmake — dependency direction inside the portable core.
#
# Layers: 0 foundation (pool/grid/wrap/lex/diag/...), 1 document and
# backends (doc/save/snapshot/print/view/series/glyphs), 2 edit state
# (brd_edit_*). A file may include files of its own or a lower layer.
# The few existing upward edges are listed in allowed_upward; a new one
# must be reviewed and added deliberately.
#
# Invoked as: cmake -DBRED4_SOURCE_DIR=<project root> -P <this script>
# Script mode does not inherit policy versions; IN_LIST (CMP0057) needs
# this on CMake < 3.31.

cmake_minimum_required(VERSION 3.28)

if (NOT DEFINED BRED4_SOURCE_DIR)
  message(FATAL_ERROR "core layers check: BRED4_SOURCE_DIR not provided")
endif()

set(core_dir "${BRED4_SOURCE_DIR}/src/core")
file(GLOB_RECURSE core_files
     "${core_dir}/*.c"
     "${core_dir}/*.h")

if (NOT core_files)
  message(FATAL_ERROR "core layers check: no files found under src/core")
endif()

set(allowed_upward
    "brd_bracket.h|brd_doc.h"
    "brd_deriv.h|brd_doc.h"
    "brd_grid.h|brd_doc.h"
    "brd_mru.h|brd_view_persist.h"
    "brd_search.h|brd_doc.h"
    "brd_wrap.h|brd_doc.h"
    "diag/brd_diag.h|brd_doc.h"
    "lex/brd_lex.h|brd_doc.h")

function(core_layer rel out)
  get_filename_component(base "${rel}" NAME)
  if (base MATCHES "^brd_edit_")
    set(${out} 2 PARENT_SCOPE)
  elseif (base MATCHES "^(brd_doc|brd_save|brd_snapshot|brd_print|brd_view|brd_series|brd_glyphs)")
    set(${out} 1 PARENT_SCOPE)
  else ()
    set(${out} 0 PARENT_SCOPE)
  endif ()
endfunction()

set(violations "")
foreach (src IN LISTS core_files)
  file(RELATIVE_PATH src_rel "${core_dir}" "${src}")
  core_layer("${src_rel}" src_layer)
  file(READ "${src}" content)
  string(REGEX MATCHALL "#include[ \t]+\"([^\"]+)\"" includes "${content}")
  foreach (line IN LISTS includes)
    string(REGEX REPLACE "^#include[ \t]+\"([^\"]+)\"$" "\\1" inc "${line}")
    if (inc MATCHES "^core/")
      string(SUBSTRING "${inc}" 5 -1 inc)
    endif ()
    if (EXISTS "${core_dir}/${inc}" AND NOT IS_DIRECTORY "${core_dir}/${inc}")
      set(dst "${inc}")
    else ()
      get_filename_component(inc_base "${inc}" NAME)
      file(GLOB_RECURSE cand "${core_dir}/${inc_base}")
      list(LENGTH cand cand_n)
      if (cand_n EQUAL 1)
        file(RELATIVE_PATH dst "${core_dir}" "${cand}")
      elseif (cand_n GREATER 1)
        message(FATAL_ERROR
          "${src_rel}: include '${inc}' is ambiguous inside src/core; "
          "spell it relative to src/core")
      else ()
        string(APPEND violations
          "  ${src_rel}: include '${inc}' does not resolve inside src/core\n")
        continue()
      endif ()
    endif ()
    core_layer("${dst}" dst_layer)
    if (src_layer LESS dst_layer)
      set(pair "${src_rel}|${dst}")
      if (NOT pair IN_LIST allowed_upward)
        string(APPEND violations
          "  ${src_rel} (layer ${src_layer}) -> ${dst} (layer ${dst_layer})\n")
      endif ()
    endif ()
  endforeach ()
endforeach ()

if (violations)
  message(FATAL_ERROR
    "core layer policy FAILED (new upward include):\n${violations}"
    "Add the dependency to tests/check_core_layers.cmake only after review.")
endif ()
message(STATUS "core layer policy: OK")
