# Freshness of checked-in generator outputs. PYTHON, SOURCE_DIR and
# LEX_VM (0/1) come from CMakeLists; the tier-A pass recompiles every
# grammar (~45 s) and therefore has its own slow entry.
cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED PYTHON OR NOT DEFINED SOURCE_DIR)
  message(FATAL_ERROR "PYTHON and SOURCE_DIR are required")
endif()

function(run_check label script)
  execute_process(
    COMMAND ${PYTHON} -I -B ${SOURCE_DIR}/tools/${script} ${ARGN}
    WORKING_DIRECTORY ${SOURCE_DIR}
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${label} is out of date (exit ${rc})\n${out}${err}")
  endif()
  message(STATUS "${label}: ok")
endfunction()

run_check("tier-B lex tables" gen_lex_tables.py --check)
run_check("language registry" gen_lang_table.py --check)
run_check("print font blob" gen_font_blob.py --check)
run_check("Unicode ranges" gen_tables.py --check)
run_check("case-fold table" gen_fold_table.py --check)
run_check("file-type hints" gen_file_types.py --check)

if(LEX_VM)
  run_check("tier-A lex VM blobs" gen_lex_vm.py --all --check)
endif()
