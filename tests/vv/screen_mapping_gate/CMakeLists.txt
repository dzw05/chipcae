cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(screen_mapping_gate LANGUAGES CXX)
    enable_testing()
endif()
option(CHIPCAE_BUILD_TESTS "Build acceptance tests" ON)
if(NOT CHIPCAE_BUILD_TESTS)
    message(FATAL_ERROR "screen_vv_mapping requires CHIPCAE_BUILD_TESTS=ON")
endif()
add_library(screen_mapping_gate STATIC src/integrate.cpp src/checker.cpp src/report.cpp)
target_compile_features(screen_mapping_gate PUBLIC cxx_std_20)
target_include_directories(screen_mapping_gate PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
add_executable(screen_mapping_gate_tests tests/test_mapping.cpp fixtures/generate.cpp
    fixtures/positive_vectors.cpp fixtures/mutations.cpp)
target_include_directories(screen_mapping_gate_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_link_libraries(screen_mapping_gate_tests PRIVATE screen_mapping_gate)
foreach(target screen_mapping_gate screen_mapping_gate_tests)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
        $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
endforeach()
add_test(NAME screen_vv_mapping COMMAND screen_mapping_gate_tests
    "${CMAKE_CURRENT_BINARY_DIR}/mapping-test-metrics.tsv")
set_tests_properties(screen_vv_mapping PROPERTIES TIMEOUT 120 LABELS "screen;vv;tierA;numerical")
