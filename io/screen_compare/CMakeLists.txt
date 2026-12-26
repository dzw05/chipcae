cmake_minimum_required(VERSION 3.28)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(screen_compare_acceptance LANGUAGES CXX)
    enable_testing()
endif()
option(CHIPCAE_BUILD_TESTS "Build acceptance tests" ON)
option(CHIPCAE_WARNINGS_AS_ERRORS "Treat warnings as errors" ON)
set(SCREEN_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Read-only repository primitives")
if(NOT TARGET jsoncons::jsoncons)
    find_package(jsoncons CONFIG QUIET)
endif()
if(NOT TARGET jsoncons::jsoncons)
    find_path(screen_json_include jsoncons/json.hpp
        HINTS "${SCREEN_REPO_ROOT}/desktop/third_party/jsoncons/include" REQUIRED)
    add_library(jsoncons::jsoncons INTERFACE IMPORTED)
    set_target_properties(jsoncons::jsoncons PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${screen_json_include}")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
include("${SCREEN_REPO_ROOT}/cmake/ChipcaeWarnings.cmake")
if(TARGET chipcae::jobmgr)
    set(screen_hash_target chipcae::jobmgr)
else()
    add_library(screen_compare_hash STATIC "${SCREEN_REPO_ROOT}/jobmgr/src/sha256.cpp")
    target_include_directories(screen_compare_hash PUBLIC "${SCREEN_REPO_ROOT}/jobmgr/include")
    target_compile_features(screen_compare_hash PRIVATE cxx_std_20)
    chipcae_set_warnings(screen_compare_hash)
    set(screen_hash_target screen_compare_hash)
endif()
# Native configure gate: the chosen standard-library conversion must pass the
# literal internal-format vectors and binary64 round trips before it can be used.
try_run(screen_c14n_run screen_c14n_compile
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/canonical_check.cpp"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/canonical.cpp"
            "${SCREEN_REPO_ROOT}/jobmgr/src/sha256.cpp"
    CMAKE_FLAGS "-DCMAKE_CXX_STANDARD=20"
    COMPILE_DEFINITIONS "-I${SCREEN_REPO_ROOT}/jobmgr/include"
    LINK_LIBRARIES jsoncons::jsoncons
    COMPILE_OUTPUT_VARIABLE screen_c14n_log)
if(NOT screen_c14n_compile OR NOT screen_c14n_run EQUAL 0)
    message(FATAL_ERROR "Required vector-validated canonicalizer unavailable: ${screen_c14n_log}")
endif()
message(STATUS "comparison-c14n/1: literal vectors and 10000 binary64 round trips validated")
add_library(screen_compare STATIC src/input_validation.cpp src/compare.cpp src/reuse.cpp
    src/canonical.cpp src/comparison_codec.cpp src/comparison_store.cpp src/driver.cpp)
target_compile_features(screen_compare PUBLIC cxx_std_20)
target_include_directories(screen_compare PRIVATE "${SCREEN_REPO_ROOT}/io/include")
target_link_libraries(screen_compare PUBLIC jsoncons::jsoncons PRIVATE ${screen_hash_target})
chipcae_set_warnings(screen_compare)
add_executable(screen-compare tools/compare_main.cpp)
target_link_libraries(screen-compare PRIVATE screen_compare)
chipcae_set_warnings(screen-compare)
if(CHIPCAE_BUILD_TESTS)
    configure_file(tools/measure.py screen-compare-cost COPYONLY)
    foreach(sample acceptance case-v3 section-6-1)
        configure_file(fixtures/${sample}.json cost-inputs/${sample}.json COPYONLY)
    endforeach()
    add_executable(screen_compare_acceptance_adapter tests/adapter.cpp)
    target_link_libraries(screen_compare_acceptance_adapter PRIVATE screen_compare)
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
    add_test(NAME screen_compare_origins_policy
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/origins_policy.py"
            --driver $<TARGET_FILE:screen_compare_acceptance_adapter>
            --fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
            --output "${CMAKE_CURRENT_BINARY_DIR}/origins-policy")
    set_tests_properties(screen_compare_origins_policy PROPERTIES
        LABELS "screen;M5;numerical" TIMEOUT 60)
    set_tests_properties(screen_coupling_compare PROPERTIES
        LABELS "screen;M5;numerical" TIMEOUT "${screen_timeout}")
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_compare_production_entry tests/production_entry.cpp)
    target_link_libraries(screen_compare_production_entry PRIVATE screen_compare)
    chipcae_set_warnings(screen_compare_production_entry)
    add_test(NAME screen_compare_production_entry COMMAND screen_compare_production_entry
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/acceptance.json")
    set_tests_properties(screen_compare_production_entry PROPERTIES LABELS "screen;M5;numerical" TIMEOUT 60)
endif()
