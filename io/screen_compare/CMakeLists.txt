cmake_minimum_required(VERSION 3.28)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(screen_compare_acceptance LANGUAGES CXX)
    enable_testing()
endif()
option(CHIPCAE_BUILD_TESTS "Build acceptance tests" ON)
option(CHIPCAE_WARNINGS_AS_ERRORS "Treat warnings as errors" ON)
set(SCREEN_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Read-only repository primitives")
if(CHIPCAE_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    include("${SCREEN_REPO_ROOT}/cmake/ChipcaeWarnings.cmake")
    add_executable(screen_compare_acceptance_adapter tests/adapter.cpp)
    target_compile_features(screen_compare_acceptance_adapter PRIVATE cxx_std_20)
    chipcae_set_warnings(screen_compare_acceptance_adapter)
    # 900 s lock window + 5 s per enumerated case, including failure evidence.
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/acceptance.json" cases_json)
    string(JSON case_count LENGTH "${cases_json}")
    math(EXPR screen_timeout "900 + 5 * ${case_count}")
    message(STATUS "screen_coupling_compare: ${case_count} cases; TIMEOUT=${screen_timeout}s")
    add_test(NAME screen_coupling_compare
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/acceptance.py"
            --driver $<TARGET_FILE:screen_compare_acceptance_adapter>
            --fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
            --output "${CMAKE_CURRENT_BINARY_DIR}/acceptance")
    set_tests_properties(screen_coupling_compare PROPERTIES
        LABELS "screen;M5;numerical" TIMEOUT "${screen_timeout}")
endif()
