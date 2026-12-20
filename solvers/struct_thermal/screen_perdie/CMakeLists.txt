cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(screen_solve_perdie LANGUAGES CXX)
endif()

option(CHIPCAE_BUILD_TESTS "Build the per-die acceptance test" ON)
if(CHIPCAE_BUILD_TESTS)
    enable_testing()
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)

    set(vectors "${CMAKE_CURRENT_BINARY_DIR}/vectors.inc")
    add_custom_command(OUTPUT "${vectors}"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/generate.py" "${vectors}"
        DEPENDS fixtures/generate.py fixtures/non-square-index.json fixtures/case-v3.json
        VERBATIM)
    add_executable(screen_perdie_aggregate tests/aggregate.cpp "${vectors}")
    target_include_directories(screen_perdie_aggregate PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_features(screen_perdie_aggregate PRIVATE cxx_std_20)
    set_target_properties(screen_perdie_aggregate PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(screen_perdie_aggregate PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Werror>
        $<$<CXX_COMPILER_ID:MSVC>:/W4 /WX>)

    add_test(NAME screen_solve_perdie
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_output.py"
                "$<TARGET_FILE:screen_perdie_aggregate>")
    set_tests_properties(screen_solve_perdie PROPERTIES
        TIMEOUT 600 LABELS "screen;M3;tierA;numerical")
endif()
