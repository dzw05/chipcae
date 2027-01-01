cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(screen_solve_perdie LANGUAGES CXX)
endif()

if(NOT TARGET Kokkos::kokkos)
    # Standard package locations and explicit Kokkos_ROOT take precedence.
    # Also support a sibling deps install and compiler-specific prefixes
    # alongside a toolchain already supplied through CMAKE_PREFIX_PATH.
    set(perdie_prefixes "${CMAKE_CURRENT_SOURCE_DIR}/../../../../deps/kokkos")
    if(jsoncons_ROOT)
        list(APPEND perdie_prefixes "${jsoncons_ROOT}/../kokkos")
    endif()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        string(REGEX MATCH "^[0-9]+" gcc_major "${CMAKE_CXX_COMPILER_VERSION}")
        file(TO_CMAKE_PATH "$ENV{CMAKE_PREFIX_PATH}" env_prefixes)
        foreach(prefix IN LISTS CMAKE_PREFIX_PATH env_prefixes)
            file(GLOB compiler_prefixes LIST_DIRECTORIES true
                 "${prefix}/../../../*-gcc${gcc_major}/prefix/kokkos")
            list(APPEND perdie_prefixes ${compiler_prefixes})
        endforeach()
    endif()
    find_package(Kokkos 4.3 CONFIG REQUIRED PATHS ${perdie_prefixes})
endif()

function(perdie_warnings target)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Werror>
        $<$<CXX_COMPILER_ID:MSVC>:/W4 /WX>)
endfunction()

add_library(chipcae_screen_perdie_v1
    src/field_adapter.cpp src/perdie.cpp src/outside_spot.cpp
    src/probes.cpp src/risk.cpp src/ordered_output.cpp src/structured_result_adapter.cpp)
add_library(chipcae::screen_perdie_v1 ALIAS chipcae_screen_perdie_v1)
target_compile_features(chipcae_screen_perdie_v1 PUBLIC cxx_std_20)
target_include_directories(chipcae_screen_perdie_v1 PUBLIC include)
target_link_libraries(chipcae_screen_perdie_v1 PUBLIC Kokkos::kokkos PRIVATE)
perdie_warnings(chipcae_screen_perdie_v1)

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
    target_link_libraries(screen_perdie_aggregate PRIVATE chipcae::screen_perdie_v1)
    perdie_warnings(screen_perdie_aggregate)

    add_executable(screen_perdie_structured_adapter tests/structured_result_adapter.cpp)
    target_link_libraries(screen_perdie_structured_adapter PRIVATE chipcae::screen_perdie_v1)
    perdie_warnings(screen_perdie_structured_adapter)
    add_test(NAME screen_perdie_structured_adapter
        COMMAND Python3::Interpreter -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_structured_result_adapter.py"
            "$<TARGET_FILE:screen_perdie_structured_adapter>")
    set_tests_properties(screen_perdie_structured_adapter PROPERTIES
        ENVIRONMENT "OMP_NUM_THREADS=2;OMP_PROC_BIND=false"
        TIMEOUT 60 LABELS "screen;M3;tierA;numerical")

    if(TARGET chipcae::struct_thermal)
        add_executable(screen_perdie_structured_solver tests/structured_solver_result.cpp)
        target_link_libraries(screen_perdie_structured_solver PRIVATE
            chipcae::struct_thermal chipcae::screen_perdie_v1)
        perdie_warnings(screen_perdie_structured_solver)
        add_test(NAME screen_perdie_structured_solver
            COMMAND screen_perdie_structured_solver)
        set_tests_properties(screen_perdie_structured_solver PROPERTIES
            ENVIRONMENT "OMP_NUM_THREADS=2;OMP_PROC_BIND=false"
            TIMEOUT 60 LABELS "screen;M3;tierA;numerical")
        add_test(NAME screen_perdie_s1_projection
            COMMAND Python3::Interpreter -B
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_s1_projection.py"
                "$<TARGET_FILE:screen_perdie_structured_adapter>"
                "$<TARGET_FILE:screen_perdie_structured_solver>")
        set_tests_properties(screen_perdie_s1_projection PROPERTIES
            ENVIRONMENT "OMP_NUM_THREADS=2;OMP_PROC_BIND=false"
            TIMEOUT 60 LABELS "screen;M3;tierA;numerical")
    endif()

    add_test(NAME screen_solve_perdie
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_output.py"
                "$<TARGET_FILE:screen_perdie_aggregate>")
    set_tests_properties(screen_solve_perdie PROPERTIES
        ENVIRONMENT "OMP_NUM_THREADS=2;OMP_PROC_BIND=false"
        TIMEOUT 600 LABELS "screen;M3;tierA;numerical")
endif()

# Reuse the repository streaming SHA-256 implementation.
get_filename_component(screen_hash_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
target_sources(chipcae_screen_perdie_v1 PRIVATE "${screen_hash_root}/jobmgr/src/sha256.cpp")
target_include_directories(chipcae_screen_perdie_v1 PRIVATE
    "${screen_hash_root}/jobmgr/include" "${screen_hash_root}/jobmgr/src")
