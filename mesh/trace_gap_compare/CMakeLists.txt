cmake_minimum_required(VERSION 3.22)
project(trace_gap_compare LANGUAGES CXX)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

option(CHIPCAE_BUILD_TESTS "Run the trace gap acceptance test" ON)
option(CHIPCAE_WARNINGS_AS_ERRORS "Treat warnings as errors" ON)
include(../../cmake/ChipcaeWarnings.cmake)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Leaf build type" FORCE)
endif()
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
get_filename_component(gap_repo "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(GAP_MAPPING_ROOT "${gap_repo}")
set(GAP_SOLVER_ROOT "${gap_repo}")
set(CHIPCAE_SOURCE_SHA "" CACHE STRING "Explicit source commit for packaged source builds")
set(source_sha "${CHIPCAE_SOURCE_SHA}")
set(source_dirty "false")
if(NOT source_sha)
    execute_process(COMMAND git -C "${gap_repo}" rev-parse HEAD
        OUTPUT_VARIABLE source_sha OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE sha_rc)
    execute_process(COMMAND git -C "${gap_repo}" status --porcelain --untracked-files=all
        OUTPUT_VARIABLE source_status OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE status_rc)
    if(NOT sha_rc EQUAL 0 OR NOT status_rc EQUAL 0)
        set(source_sha "unknown")
        set(source_dirty "null")
    elseif(source_status)
        set(source_dirty "true")
    endif()
endif()
if(NOT source_sha MATCHES "^[0-9a-fA-F]+$" OR NOT source_sha MATCHES "^........................................$")
    set(source_sha "unknown")
    set(source_dirty "null")
endif()

find_package(Kokkos 4.3 REQUIRED)
foreach(device IN LISTS Kokkos_DEVICES)
    if(NOT device MATCHES "^(SERIAL|OPENMP|THREADS)$")
        message(FATAL_ERROR "Use a CPU Kokkos build for this experiment")
    endif()
endforeach()
find_package(jsoncons CONFIG REQUIRED)
find_package(Clipper2 2.0.1 EXACT CONFIG QUIET)
if(NOT TARGET Clipper2)
    include(FetchContent)
    foreach(feature UTILS EXAMPLES TESTS HI_PRECISION)
        set(CLIPPER2_${feature} OFF CACHE BOOL "Minimal Clipper2" FORCE)
    endforeach()
    set(CLIPPER2_USINGZ OFF CACHE STRING "Non-Z library" FORCE)
    set(FETCHCONTENT_SOURCE_DIR_CLIPPER2 "$ENV{FETCHCONTENT_SOURCE_DIR_CLIPPER2}"
        CACHE PATH "Optional local Clipper2 2.0.1 source")
    # Same archive and digest as cmake/ChipcaeDependencies.cmake.
    FetchContent_Declare(Clipper2
        URL https://github.com/PolyClipping/Clipper2/archive/refs/tags/Clipper2_2.0.1.tar.gz
        URL_HASH SHA256=2a3693aceab4aed3e39b743e038d87701acc53cf05ed7b2013aab3e0aec5287e
        SOURCE_SUBDIR CPP)
    FetchContent_MakeAvailable(Clipper2)
    if(NOT Clipper2_VERSION VERSION_EQUAL 2.0.1)
        get_target_property(clip_version Clipper2 VERSION)
        if(NOT clip_version VERSION_EQUAL 2.0.1)
            message(FATAL_ERROR "Expected Clipper2 2.0.1")
        endif()
    endif()
endif()

# The launcher starts a fresh CPU process per measurement, including each reference level.
set(driver "${CMAKE_CURRENT_BINARY_DIR}/trace_gap_compare")
configure_file(src/compare.py.in "${driver}" @ONLY
    FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${driver}" --check-sources
    COMMAND_ERROR_IS_FATAL ANY)
add_custom_target(check_gap_sources COMMAND Python3::Interpreter "${driver}" --check-sources)

function(add_solver)
    set(CHIPCAE_BUILD_TESTS OFF)
    add_subdirectory("${GAP_SOLVER_ROOT}/solvers/struct_thermal" solver EXCLUDE_FROM_ALL)
endfunction()
add_solver()
add_dependencies(chipcae_struct_thermal check_gap_sources)
set(background "${GAP_MAPPING_ROOT}/mesh/background")
add_library(gap_mapping STATIC "${background}/src/trace_mapping.cpp" "${background}/src/trace_field.cpp")
add_dependencies(gap_mapping check_gap_sources)
target_include_directories(gap_mapping PUBLIC "${background}/include"
    "${GAP_MAPPING_ROOT}/schema/include" "${GAP_MAPPING_ROOT}/core/include"
    PRIVATE "${GAP_MAPPING_ROOT}/material/include" "${GAP_MAPPING_ROOT}/io/include")
target_compile_features(gap_mapping PUBLIC cxx_std_20)
target_compile_definitions(gap_mapping PRIVATE CHIPCAE_ENABLE_ECAD=1)
target_compile_options(gap_mapping PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>)
target_link_libraries(gap_mapping PRIVATE Clipper2)
chipcae_set_warnings(gap_mapping)

add_library(gap_measure STATIC src/measure.cpp)
target_link_libraries(gap_measure PUBLIC chipcae::struct_thermal)
target_include_directories(gap_measure PUBLIC src)
chipcae_set_warnings(gap_measure)
add_executable(gap_worker src/main.cpp src/mapping_baseline.cpp src/upscale.cpp src/thermal_adapter.cpp)
target_link_libraries(gap_worker PRIVATE gap_measure gap_mapping jsoncons::jsoncons)
chipcae_set_warnings(gap_worker)
add_custom_target(trace_gap_compare ALL DEPENDS gap_worker)

if(CHIPCAE_BUILD_TESTS)
    enable_testing()
    add_executable(test_gap_revisions tests/test_revisions.cpp)
    target_link_libraries(test_gap_revisions PRIVATE gap_measure)
    chipcae_set_warnings(test_gap_revisions)
    add_test(NAME trace_gap_drop_compare
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_compare.py"
                "$<TARGET_FILE:test_gap_revisions>" "${driver}" "${source_sha}")
    set_tests_properties(trace_gap_drop_compare PROPERTIES
        LABELS "mesh;numerical" TIMEOUT 600
        ENVIRONMENT "OMP_NUM_THREADS=1;OMP_PROC_BIND=false")
endif()
