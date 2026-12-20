cmake_minimum_required(VERSION 3.20)
project(screen_patch_check LANGUAGES CXX)
option(CHIPCAE_BUILD_TESTS "Build acceptance tests" ON)
find_path(PATCH_CHECK_JSON_INCLUDE jsoncons/json.hpp
  HINTS "${CMAKE_CURRENT_SOURCE_DIR}/../../desktop/third_party/jsoncons/include"
  REQUIRED)
add_executable(patch_check_stub src/stub.cpp src/input.cpp)
target_include_directories(patch_check_stub PRIVATE include)
target_include_directories(patch_check_stub SYSTEM PRIVATE "${PATCH_CHECK_JSON_INCLUDE}")
target_compile_features(patch_check_stub PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(patch_check_stub PRIVATE /W4 /WX)
else()
  target_compile_options(patch_check_stub PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
if(CHIPCAE_BUILD_TESTS)
  enable_testing()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME screen_patch_check COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/aggregate.py"
    $<TARGET_FILE:patch_check_stub> "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/manifest.json"
    "${CMAKE_CURRENT_BINARY_DIR}/evidence")
  set_tests_properties(screen_patch_check PROPERTIES TIMEOUT 180 LABELS "screen;mesh;tierA;numerical")
endif()
