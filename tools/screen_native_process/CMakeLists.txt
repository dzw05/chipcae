cmake_minimum_required(VERSION 3.28)
project(screen_native_process LANGUAGES CXX)
find_package(jsoncons CONFIG REQUIRED)
set(case_src "${CMAKE_CURRENT_SOURCE_DIR}/../../solvers/struct_thermal/screen_operator_compare/src")
add_executable(screen_native_convert convert.cpp "${case_src}/case_v2.cpp")
target_include_directories(screen_native_convert PRIVATE "${case_src}")
target_link_libraries(screen_native_convert PRIVATE jsoncons::jsoncons)
target_compile_features(screen_native_convert PRIVATE cxx_std_20)
target_compile_options(screen_native_convert PRIVATE -Wall -Wextra -Wpedantic -Werror)
enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(SCREEN_PRE_SNAP_CONVERTER "" CACHE FILEPATH
    "screen_native_convert built from commit 4b6ba0be, for the pre-fix counterexample")
foreach(case small_contract synthetic_scale_snapped pre_snap_failure_counterexample
        thin_layer_kept distinct_interfaces ambiguous_multiple_edges chain_rejected)
    add_test(NAME screen_native_process_${case} COMMAND ${Python3_EXECUTABLE}
        "${CMAKE_CURRENT_SOURCE_DIR}/test.py" $<TARGET_FILE:screen_native_convert> ${case}
        "${SCREEN_PRE_SNAP_CONVERTER}")
    set_tests_properties(screen_native_process_${case} PROPERTIES TIMEOUT 120
        LABELS "screen;tierA" SKIP_RETURN_CODE 77)
endforeach()
