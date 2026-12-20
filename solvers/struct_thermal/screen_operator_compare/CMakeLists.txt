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

# Prefer explicit packages/targets. Standalone layouts can provide sibling
# deps and a checkout, or a staged source archive beside a toolchain tree.
set(SCREEN_N1_ROOT "$ENV{SCREEN_N1_ROOT}" CACHE PATH "Root of the pinned N1 repository")
set(n1_revision 92e746865b3e2c20deb7103811c7f833940211ad)
get_filename_component(repo "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(prefixes "${repo}/../deps")
set(roots "${repo}" "${repo}/../chipcae-struct-thermal")
if(PROJECT_IS_TOP_LEVEL)
    cmake_path(CONVERT "$ENV{CMAKE_PREFIX_PATH}" TO_CMAKE_PATH_LIST environment_prefixes)
    string(REGEX MATCH "^[0-9]+" major "${CMAKE_CXX_COMPILER_VERSION}")
    foreach(prefix IN LISTS environment_prefixes)
        # Shared toolchain layout: <pool>/<family>/<build>/prefix.
        # Only search for the version-tagged archive and this compiler.
        if(prefix MATCHES "/prefix/?$")
            get_filename_component(pool "${prefix}/../../.." ABSOLUTE)
            if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
                file(GLOB toolchains "${pool}/*-gcc${major}/prefix")
                list(APPEND prefixes ${toolchains})
            endif()
            file(GLOB staged "${pool}/../stage-92e74686-*/src")
            list(APPEND roots ${staged})
        endif()
    endforeach()
endif()
if(NOT TARGET Kokkos::kokkos)
    find_package(Kokkos 4.3 CONFIG REQUIRED HINTS ${prefixes} PATH_SUFFIXES kokkos)
endif()
if(DEFINED Kokkos_DEVICES AND NOT OPENMP IN_LIST Kokkos_DEVICES)
    message(FATAL_ERROR "Two-thread comparison requires Kokkos OpenMP")
endif()
if(NOT TARGET jsoncons::jsoncons)
    find_package(jsoncons CONFIG REQUIRED HINTS ${prefixes} PATH_SUFFIXES jsoncons)
endif()

# Use the same-repository target directly when provided by the parent.
if(TARGET chipcae::struct_thermal)
    set(provider chipcae::struct_thermal)
    get_target_property(private_dir ${provider} CHIPCAE_N1_PRIVATE_DIR)
    get_target_property(imported ${provider} IMPORTED)
    if(imported)
        get_target_property(revision ${provider} CHIPCAE_N1_REVISION)
        if(NOT revision STREQUAL n1_revision OR NOT private_dir)
            message(FATAL_ERROR "Need N1 ${n1_revision} with private timing headers")
        endif()
    else()
        get_target_property(n1 ${provider} SOURCE_DIR)
        set(private_dir "${n1}/src")
    endif()
else()
    if(NOT SCREEN_N1_ROOT)
        find_path(n1_root solvers/struct_thermal/src/timing.hpp HINTS ${roots}
            REQUIRED DOC "Structured thermal repository (or set SCREEN_N1_ROOT)")
        set(SCREEN_N1_ROOT "${n1_root}")
    endif()
    set(n1 "${SCREEN_N1_ROOT}/solvers/struct_thermal")
    set(private_dir "${n1}/src")
    # Link just the three original translation units in place. No upstream
    # registration, options, CLI, tests or source copies.
    add_library(screen_n1 STATIC "${private_dir}/thermal.cpp"
        "${private_dir}/multigrid.cpp" "${private_dir}/audit.cpp")
    target_include_directories(screen_n1 PUBLIC "${n1}/include"
        "${SCREEN_N1_ROOT}/schema/include" "${SCREEN_N1_ROOT}/core/include")
    target_link_libraries(screen_n1 PUBLIC Kokkos::kokkos)
    screen_target(screen_n1)
    set(provider screen_n1)
endif()
function(screen_pin path sha)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    file(SHA256 "${path}" observed)
    if(NOT observed STREQUAL sha)
        message(FATAL_ERROR "Incompatible N1 bridge input ${path}, expected ${n1_revision}")
    endif()
endfunction()
screen_pin("${private_dir}/grid.hpp" f94ad29c84c7f9255ab87c406117632ce39d25deaa11778a286bb34fdecbab20)
screen_pin("${private_dir}/timing.hpp" 78a22d9014f4bc568513c57ebd1be4b092ccc35880684b3ced81a4ee2ba77dc6)
screen_pin("${private_dir}/operator.hpp" 6dfa58174cc801b4a8163003f770561768f5a0bd57d36a8294efbcc044d3885a)
screen_pin("${private_dir}/limits.hpp" 85b37ce0f6d74ad9fc929c8c396d4e0e69776256f170c5144eb29d14b23c831f)
screen_pin("${private_dir}/source.hpp" 72e6ef42e6bf95050d57a91f0437be3e039cad4ca96bf88573501d8c398fd234)
if(NOT imported)
    screen_pin("${n1}/src/thermal.cpp" 1470df3d19b985fa3feb76c1b6c26f7725ea5f347c517cac5c23d27be55e6aac)
    screen_pin("${n1}/src/multigrid.cpp" 403fbc8b4bae464837d161c5c72fbe0f2b8da62a350350f4626423b1d181559a)
    screen_pin("${n1}/src/audit.cpp" bd304258871d8c9d84948b348b45f02abff5edfc6ecb495e4fc87635cfa555b2)
    screen_pin("${n1}/include/chipcae/solvers/struct_thermal/communication.hpp" dc5351c948482eb86b7a266f26644b48b3ed66c7b5f0509dda2cdc7839dbb35c)
    screen_pin("${n1}/include/chipcae/solvers/struct_thermal/thermal.hpp" c06b17e732aad71a913290488db87ae55059520bd5c5de3e74702fa42bbb6c47)
endif()
message(STATUS "Synthetic N1 bridge ${n1_revision} from ${private_dir}")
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
