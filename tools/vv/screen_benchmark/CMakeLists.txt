# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(screen_vv_benchmark_tests LANGUAGES CXX)
    enable_testing()
endif()
option(CHIPCAE_BUILD_TESTS "Build acceptance tests" ON)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(SCREEN_BENCHMARK_BACKEND "synthetic/1" CACHE STRING "Explicit benchmark backend")
set(SCREEN_BENCHMARK_ACCEPTED_BACKEND_ROOT "" CACHE PATH "Accepted production backend root")
if(NOT SCREEN_BENCHMARK_BACKEND STREQUAL "synthetic/1")
    message(FATAL_ERROR "Requested accepted production backend is unavailable: no accepted adapter/revision/evidence is registered (root=${SCREEN_BENCHMARK_ACCEPTED_BACKEND_ROOT})")
endif()
if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_vv_float_vectors tests/float_vectors.cpp)
    target_compile_features(screen_vv_float_vectors PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(screen_vv_float_vectors PRIVATE /W4 /WX)
    else()
        target_compile_options(screen_vv_float_vectors PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME screen_vv_benchmark
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/aggregate.py"
            --output "${CMAKE_CURRENT_BINARY_DIR}/acceptance"
            --float-vectors "$<TARGET_FILE:screen_vv_float_vectors>")
    set_tests_properties(screen_vv_benchmark PROPERTIES
        TIMEOUT 300 LABELS "screen;INT;numerical")
endif()
