# Bred4 visual sample for the CMake grammar.
cmake_minimum_required(VERSION 3.20)

project(Bred4Demo LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(SOURCES
    ${SRC_DIR}/main.c
    ${SRC_DIR}/util.c
)

option(BRED4_DEMO_TESTS "Build demo tests" ON)
if(BRED4_DEMO_TESTS AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  add_definitions(-D_CRT_SECURE_NO_WARNINGS)
elseif(MSVC)
  add_compile_options(/W4)
else()
  add_compile_options(-Wall -Wextra)
endif()

find_package(Threads REQUIRED)
add_library(bred4_demo STATIC ${SOURCES})
target_include_directories(bred4_demo PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
target_link_libraries(bred4_demo PRIVATE Threads::Threads)

add_executable(bred4_demo_app src/main.c)
target_link_libraries(bred4_demo_app PRIVATE bred4_demo)

foreach(header IN LISTS DEMO_HEADERS)
  message(STATUS "Header: ${header}")
endforeach()

function(bred4_demo_report target)
  get_target_property(type ${target} TYPE)
  message(STATUS "${target}: ${type}")
endfunction()

bred4_demo_report(bred4_demo)

#[[ Bracket comment:
     this block can span lines and contains [brackets] and ${variables}.
]]
set(BRACKET_ARG [[raw argument with ${not_a_variable} and "quotes"]])
string(APPEND BRACKET_ARG " / suffix")
message(STATUS ${BRACKET_ARG})

if(DEFINED ENV{BRED4_DEMO_FLAGS})
  message(STATUS "env flags: $ENV{BRED4_DEMO_FLAGS}")
endif()

set(GENERATOR_EXPR $<IF:$<CONFIG:Debug>,debug,release>)
set(ESCAPED "quote: \" and backslash: \\ and newline: \n")
set(NUMBER 42)
