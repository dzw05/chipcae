cmake_minimum_required(VERSION 3.22)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(screen_zline_scan LANGUAGES CXX)
    option(CHIPCAE_BUILD_TESTS "Enable the z-line screen" ON)
    enable_testing()
endif()
if(NOT CHIPCAE_BUILD_TESTS)
    message(FATAL_ERROR "The z-line screen requires CHIPCAE_BUILD_TESTS")
endif()
if(NOT TARGET chipcae::struct_thermal)
    find_package(Kokkos 4.3 REQUIRED)
    include(../../../cmake/ChipcaeWarnings.cmake)
    add_subdirectory(.. thermal-core)
endif()
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(core "${CMAKE_CURRENT_SOURCE_DIR}/../src")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${core}/multigrid.cpp")
file(SHA256 "${core}/multigrid.cpp" mg_sha)
add_executable(screen_zline_scan adapter.cpp)
target_include_directories(screen_zline_scan PRIVATE "${core}")
target_link_libraries(screen_zline_scan PRIVATE chipcae::struct_thermal)
chipcae_set_warnings(screen_zline_scan)
foreach(mode diagnostic scan)
    if(mode STREQUAL "diagnostic")
        set(test_name screen_ls_zline_trace)
    else()
        set(test_name screen_ls_zline)
    endif()
    add_test(NAME ${test_name} COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/check.py" $<TARGET_FILE:screen_zline_scan> ${mg_sha} ${mode})
    set_tests_properties(${test_name} PROPERTIES LABELS "screen;M3;numerical;tierA;owner:M3"
        TIMEOUT 300 ENVIRONMENT "OMP_NUM_THREADS=1;OMP_PROC_BIND=false;OPENBLAS_NUM_THREADS=1")
endforeach()

# Optional offline diagnostic, separate from solver acceptance.
add_custom_target(zline_precision
    COMMAND "${CMAKE_COMMAND}" -E env OPENBLAS_NUM_THREADS=1 "${Python3_EXECUTABLE}"
        -B "${CMAKE_CURRENT_SOURCE_DIR}/precision.py"
    VERBATIM)
