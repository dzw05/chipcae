cmake_minimum_required(VERSION 3.28)
project(screen_operator_compare LANGUAGES CXX)

option(CHIPCAE_BUILD_TESTS "Build operator comparison tests" ON)
if(NOT UNIX)
    message(FATAL_ERROR "The isolated CPU benchmark requires POSIX process and RSS support")
endif()
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
function(screen_target target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(${target} PRIVATE
        "$<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>")
endfunction()

# Dependencies and core must come from this repository.
get_filename_component(repo "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(prefixes "${repo}/../deps")
execute_process(COMMAND git -C "${repo}" rev-parse HEAD
    OUTPUT_VARIABLE n1_revision OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
if(NOT TARGET Kokkos::kokkos)
    find_package(Kokkos 4.3 CONFIG REQUIRED HINTS ${prefixes} PATH_SUFFIXES kokkos)
endif()
if(DEFINED Kokkos_DEVICES AND NOT OPENMP IN_LIST Kokkos_DEVICES)
    message(FATAL_ERROR "Two-thread comparison requires Kokkos OpenMP")
endif()
if(NOT TARGET jsoncons::jsoncons)
    find_package(jsoncons CONFIG REQUIRED HINTS ${prefixes} PATH_SUFFIXES jsoncons)
endif()

set(n1 "${repo}/solvers/struct_thermal")
set(private_dir "${n1}/src")
if(TARGET chipcae::struct_thermal)
    set(provider chipcae::struct_thermal)
    get_target_property(imported ${provider} IMPORTED)
    get_target_property(source_dir ${provider} SOURCE_DIR)
    if(imported OR NOT source_dir STREQUAL n1)
        message(FATAL_ERROR "Unverifiable structured thermal provider")
    endif()
else()
    add_library(screen_core STATIC "${private_dir}/thermal.cpp"
        "${private_dir}/multigrid.cpp" "${private_dir}/audit.cpp")
    target_include_directories(screen_core PUBLIC "${n1}/include"
        "${repo}/schema/include" "${repo}/core/include")
    target_link_libraries(screen_core PUBLIC Kokkos::kokkos)
    screen_target(screen_core)
    set(provider screen_core)
endif()
message(STATUS "Same-repository core ${n1_revision} from ${private_dir}")
add_library(screen_operator_compare STATIC src/compare.cpp src/prototype_adapter_v1.cpp
    src/worker.cpp src/replay.cpp src/evidence.cpp src/case.cpp src/io.cpp)
target_include_directories(screen_operator_compare PUBLIC include PRIVATE "${private_dir}")
target_compile_definitions(screen_operator_compare PRIVATE SCREEN_N1_REVISION="${n1_revision}")
target_link_libraries(screen_operator_compare PRIVATE ${provider} Kokkos::kokkos
    jsoncons::jsoncons)
screen_target(screen_operator_compare)

add_executable(screen_compare src/main.cpp)
target_link_libraries(screen_compare PRIVATE screen_operator_compare)
screen_target(screen_compare)

if(CHIPCAE_BUILD_TESTS)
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
        "${CMAKE_CURRENT_BINARY_DIR}/cases.hpp")
    target_include_directories(screen_ls_operator_tests PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
    target_link_libraries(screen_ls_operator_tests PRIVATE screen_operator_compare)
    screen_target(screen_ls_operator_tests)
    add_executable(screen_compare_ax_failure src/main.cpp tests/fault_worker.cpp)
    target_include_directories(screen_compare_ax_failure PRIVATE src)
    target_link_libraries(screen_compare_ax_failure PRIVATE screen_operator_compare)
    screen_target(screen_compare_ax_failure)
    add_dependencies(screen_ls_operator_tests screen_compare screen_compare_ax_failure)
    add_executable(screen_core_acceptance tests/core_acceptance.cpp tests/oracle.cpp
        tests/validation.cpp "${CMAKE_CURRENT_BINARY_DIR}/cases.hpp")
    target_include_directories(screen_core_acceptance PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
    target_link_libraries(screen_core_acceptance PRIVATE screen_operator_compare)
    screen_target(screen_core_acceptance)
    foreach(group binding ax reject)
        add_test(NAME screen_ls_operators_core_${group}
            COMMAND screen_core_acceptance ${group})
        set_tests_properties(screen_ls_operators_core_${group} PROPERTIES
            TIMEOUT 600 LABELS "screen;owner:M3;numerical;tierA"
            ENVIRONMENT "OMP_NUM_THREADS=2;OMP_PROC_BIND=false;KOKKOS_NUM_THREADS=2")
    endforeach()
    add_test(NAME screen_ls_operators COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/driver.py"
        "$<TARGET_FILE:screen_ls_operator_tests>" "$<TARGET_FILE:screen_compare>"
        "$<TARGET_FILE:screen_compare_ax_failure>")
    set_tests_properties(screen_ls_operators PROPERTIES
        TIMEOUT 600 LABELS "screen;owner:M3;numerical;tierA"
        ENVIRONMENT "OMP_NUM_THREADS=2;OMP_PROC_BIND=false;KOKKOS_NUM_THREADS=2"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()

# Reuse the repository streaming SHA-256 implementation.
get_filename_component(screen_hash_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
target_sources(screen_operator_compare PRIVATE "${screen_hash_root}/jobmgr/src/sha256.cpp")
target_include_directories(screen_operator_compare PRIVATE
    "${screen_hash_root}/jobmgr/include" "${screen_hash_root}/jobmgr/src")
