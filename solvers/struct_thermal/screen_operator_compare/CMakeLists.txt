cmake_minimum_required(VERSION 3.28)
project(screen_operator_compare LANGUAGES CXX)

option(CHIPCAE_BUILD_TESTS "Build operator comparison tests" ON)
if(NOT CHIPCAE_BUILD_TESTS)
    return()
endif()
if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    configure_file(tests/parent.cmake.in parent/CMakeLists.txt @ONLY)
endif()

find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cases.hpp"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/generate.py"
            "${CMAKE_CURRENT_BINARY_DIR}/cases.hpp"
    DEPENDS fixtures/generate.py
    VERBATIM)

add_executable(screen_ls_operator_tests
    tests/aggregate.cpp tests/validation.cpp tests/scenarios.cpp tests/oracle.cpp
    tests/missing_driver.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/cases.hpp")
target_include_directories(screen_ls_operator_tests PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_compile_features(screen_ls_operator_tests PRIVATE cxx_std_20)
set_target_properties(screen_ls_operator_tests PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(screen_ls_operator_tests PRIVATE
    "$<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>"
    "$<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>")

add_test(NAME screen_ls_operators COMMAND screen_ls_operator_tests)
set_tests_properties(screen_ls_operators PROPERTIES
    TIMEOUT 600 LABELS "screen;owner:M3;numerical;tierA"
    ENVIRONMENT "OMP_NUM_THREADS=2;OMP_PROC_BIND=false;KOKKOS_NUM_THREADS=2"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
