cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(screen_decision_score_tests LANGUAGES NONE)
    option(CHIPCAE_BUILD_TESTS "Enable acceptance tests" ON)
    enable_testing()
endif()
if(CHIPCAE_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    configure_file(tests/benchmark.py.in score_bench @ONLY)
    file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/score_bench"
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
    add_test(NAME screen_decision_score
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tests.py")
    set_tests_properties(screen_decision_score PROPERTIES
        TIMEOUT 60 LABELS "screen;tierA"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()
