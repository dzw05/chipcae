cmake_minimum_required(VERSION 3.22)
project(trace_gap_compare LANGUAGES CXX)

option(CHIPCAE_BUILD_TESTS "Run the trace gap acceptance test" ON)
option(CHIPCAE_WARNINGS_AS_ERRORS "Treat warnings as errors" ON)
include(../../cmake/ChipcaeWarnings.cmake)

if(CHIPCAE_BUILD_TESTS)
    enable_testing()
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    add_executable(test_gap_revisions tests/test_revisions.cpp)
    target_compile_features(test_gap_revisions PRIVATE cxx_std_20)
    target_include_directories(test_gap_revisions PRIVATE src tests/stubs)
    chipcae_set_warnings(test_gap_revisions)

    add_test(NAME trace_gap_drop_compare
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_compare.py"
                "$<TARGET_FILE:test_gap_revisions>"
                "$<TARGET_FILE_DIR:test_gap_revisions>/trace_gap_compare${CMAKE_EXECUTABLE_SUFFIX}")
    # Allow the numerical comparison the same ten-minute budget as tracemap FVM.
    set_tests_properties(trace_gap_drop_compare PROPERTIES
        LABELS "mesh;numerical" TIMEOUT 600
        ENVIRONMENT "OMP_NUM_THREADS=1;OMP_PROC_BIND=false")
endif()
