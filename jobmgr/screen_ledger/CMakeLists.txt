cmake_minimum_required(VERSION 3.28)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(screen_coupling_ledger_acceptance LANGUAGES CXX)
endif()
option(CHIPCAE_BUILD_TESTS "Build ledger acceptance tests" ON)
if(CHIPCAE_BUILD_TESTS)
    enable_testing()
    find_package(Python3 3 REQUIRED COMPONENTS Interpreter)
    add_executable(screen_ledger_test_subject tests/subject.cpp)
    target_compile_features(screen_ledger_test_subject PRIVATE cxx_std_20)
    target_compile_options(screen_ledger_test_subject PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
        $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/tests/expected-cases.txt" screen_cases)
    list(LENGTH screen_cases screen_case_count)
    # Each case may own one complete resource-lock window, plus process/readback overhead.
    math(EXPR screen_timeout "${screen_case_count} * (900 + 30) + 60")
    message(STATUS "screen_coupling_ledger: ${screen_case_count} cases; lock window 900s; per-case overhead 30s; TIMEOUT=${screen_timeout}s")
    add_test(NAME screen_coupling_ledger COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/acceptance.py"
        --subject $<TARGET_FILE:screen_ledger_test_subject>
        --output "${CMAKE_CURRENT_BINARY_DIR}/acceptance-evidence")
    set_tests_properties(screen_coupling_ledger PROPERTIES
        LABELS "screen;M6;tierA" TIMEOUT "${screen_timeout}"
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1;OMP_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1;PYTHONOPTIMIZE=")
endif()
