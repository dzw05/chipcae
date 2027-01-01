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
if(NOT TARGET Kokkos::kokkos)
    find_package(Kokkos 4.3 CONFIG REQUIRED HINTS ${prefixes} PATH_SUFFIXES kokkos)
endif()
if((DEFINED Kokkos_DEVICES AND NOT OPENMP IN_LIST Kokkos_DEVICES) OR
   (DEFINED Kokkos_VERSION AND Kokkos_VERSION VERSION_LESS 4.3))
    message(FATAL_ERROR "Two-thread comparison requires Kokkos OpenMP")
endif()
if(NOT TARGET jsoncons::jsoncons)
    find_package(jsoncons CONFIG REQUIRED HINTS ${prefixes} PATH_SUFFIXES jsoncons)
endif()

# Resolve the checked-out revision also in worktrees and detached BF1 builds.
function(screen_git output)
    execute_process(COMMAND git -C "${repo}" ${ARGN}
        OUTPUT_VARIABLE value OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    set(${output} "${value}" PARENT_SCOPE)
endfunction()
screen_git(core_revision rev-parse --verify HEAD)
screen_git(head_file rev-parse --path-format=absolute --git-path HEAD)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${head_file}")
screen_git(ref rev-parse --symbolic-full-name HEAD)
if(ref MATCHES "^refs/")
    screen_git(ref_file rev-parse --path-format=absolute --git-path "${ref}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ref_file}")
endif()
set(core_path solvers/struct_thermal)
set(core_dir "${repo}/${core_path}")
set(private_dir "${core_dir}/src")
set(core_units src/thermal.cpp src/multigrid.cpp src/audit.cpp)
set(manifest "")
foreach(input IN ITEMS ${core_units} src/grid.hpp src/limits.hpp src/operator.hpp
        src/source.hpp src/timing.hpp include/chipcae/solvers/struct_thermal/thermal.hpp
        include/chipcae/solvers/struct_thermal/communication.hpp)
    set(path "${core_dir}/${input}")
    file(REAL_PATH "${path}" resolved)
    screen_git(expected rev-parse --verify "${core_revision}:${core_path}/${input}")
    screen_git(actual hash-object --no-filters "${path}")
    if(NOT resolved STREQUAL path OR NOT actual STREQUAL expected)
        message(FATAL_ERROR "Structured thermal source differs from HEAD: ${input}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    string(APPEND manifest "\n${input} git-blob=${actual}")
endforeach()

if(TARGET chipcae::struct_thermal)
    set(provider chipcae::struct_thermal)
    get_target_property(imported ${provider} IMPORTED)
    get_target_property(source_dir ${provider} SOURCE_DIR)
    get_target_property(units ${provider} SOURCES)
    get_target_property(includes ${provider} INTERFACE_INCLUDE_DIRECTORIES)
    get_target_property(links ${provider} LINK_LIBRARIES)
    if(imported OR NOT source_dir STREQUAL core_dir OR
       NOT "${core_dir}/include" IN_LIST includes OR NOT Kokkos::kokkos IN_LIST links)
        message(FATAL_ERROR "Unverifiable structured thermal provider")
    endif()
    if(NOT units STREQUAL core_units)
        message(FATAL_ERROR "Unexpected structured thermal sources: ${units}")
    endif()
else()
    set(units ${core_units})
    list(TRANSFORM units PREPEND "${core_dir}/")
    add_library(screen_core STATIC ${units})
    target_include_directories(screen_core PUBLIC "${core_dir}/include"
        "${repo}/schema/include" "${repo}/core/include")
    target_link_libraries(screen_core PUBLIC Kokkos::kokkos)
    screen_target(screen_core)
    set(provider screen_core)
endif()
message(STATUS "Same-repository core ${core_revision} from ${private_dir} via ${provider}${manifest}")
string(TOUPPER "${CMAKE_BUILD_TYPE}" build_type)
set(build_info "${CMAKE_CURRENT_BINARY_DIR}/identity/$<CONFIG>")
file(GENERATE OUTPUT "${build_info}/core_build.hpp" CONTENT
"#pragma once
namespace chipcae::screen_compare::v1 {
inline constexpr char core_revision[] = \"${core_revision}\";
inline constexpr char core_build[] = R\"build(${core_path} ${provider} ${core_revision}
${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION} $<CONFIG> C++20 ${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${build_type}} $<JOIN:$<TARGET_PROPERTY:${provider},COMPILE_OPTIONS>, >${manifest})build\";
}
")
add_library(screen_operator_compare STATIC src/compare.cpp src/prototype_adapter_v1.cpp
    src/worker.cpp src/replay.cpp src/evidence.cpp src/case.cpp src/io.cpp)
target_include_directories(screen_operator_compare PUBLIC include PRIVATE "${private_dir}")
target_include_directories(screen_operator_compare PRIVATE "${build_info}")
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
    target_include_directories(screen_core_acceptance PRIVATE src "${build_info}")
    add_executable(screen_linear_bench tests/linear.cpp)
    target_include_directories(screen_linear_bench PRIVATE src "${build_info}")
    target_link_libraries(screen_linear_bench PRIVATE screen_operator_compare)
    screen_target(screen_linear_bench)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/reject")
    add_test(NAME screen_ls_operators_core_linear COMMAND screen_linear_bench scales)
    add_test(NAME screen_ls_operators_core_ax COMMAND screen_core_acceptance ax)
    foreach(group binding reject)
        add_test(NAME screen_ls_operators_core_${group} COMMAND Python3::Interpreter -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/binding.py" "$<TARGET_FILE:screen_core_acceptance>"
            ${group} "${Kokkos_DIR}" "${jsoncons_DIR}")
    endforeach()
    set_tests_properties(screen_ls_operators_core_binding PROPERTIES RUN_SERIAL TRUE)
    set_tests_properties(screen_ls_operators_core_reject PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/reject")
    foreach(group binding ax reject linear)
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
