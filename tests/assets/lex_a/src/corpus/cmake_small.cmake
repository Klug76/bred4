cmake_minimum_required(VERSION 3.20)

# comment
project(Bred4 LANGUAGES C)
set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(SOURCES ${SRC_DIR}/main.c ${SRC_DIR}/util.c)

if(MSVC)
  add_definitions(-D_CRT_SECURE_NO_WARNINGS)
else()
  add_definitions(-Wall)
endif()

add_executable(bred4 ${SOURCES})
target_link_libraries(bred4 PRIVATE foo)
string(TOUPPER "abc" OUT)
list(APPEND SOURCES "${SRC_DIR}/extra.c")
set(GEN $<CONFIG:Debug>)
#[[ bracket comment
still comment ]]
set(BRACKET [[raw argument]])
function(my_func arg)
  message(STATUS "${arg}")
endfunction()
