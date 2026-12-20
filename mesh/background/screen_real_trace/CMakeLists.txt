cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(screen_trace_real_tests LANGUAGES CXX)
    option(CHIPCAE_BUILD_TESTS "Build the trace acceptance test" ON)
    option(CHIPCAE_WARNINGS_AS_ERRORS "Treat warnings as errors" ON)
    enable_testing()
endif()

if(CHIPCAE_BUILD_TESTS)
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)

    if(TARGET screen-trace-real)
        set(trace_test_cli screen-trace-real)
    else()
        # Red phase only. Keep the missing entry point out of the product directory.
        message(STATUS "screen-trace-real unavailable; acceptance will run against a failing main")
        add_executable(trace_real_missing_main tests/missing_main.cpp)
        target_compile_features(trace_real_missing_main PRIVATE cxx_std_20)
        target_compile_options(trace_real_missing_main PRIVATE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Werror>
            $<$<CXX_COMPILER_ID:MSVC>:/W4 /WX>)
        set_target_properties(trace_real_missing_main PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tests"
            OUTPUT_NAME screen-trace-real)
        set(trace_test_cli trace_real_missing_main)
    endif()

    add_test(NAME screen_trace_real
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_aggregate.py"
                "$<TARGET_FILE:${trace_test_cli}>")
    set_tests_properties(screen_trace_real PROPERTIES
        TIMEOUT 180 LABELS "screen;mesh;tierA;numerical")
endif()
