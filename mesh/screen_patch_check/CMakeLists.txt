cmake_minimum_required(VERSION 3.20)
project(screen_patch_check LANGUAGES CXX)
option(CHIPCAE_BUILD_TESTS "Build acceptance tests" ON)
find_path(PATCH_CHECK_JSON_INCLUDE jsoncons/json.hpp
  HINTS "${CHIPCAE_REPOSITORY_ROOT}/desktop/third_party/jsoncons/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../desktop/third_party/jsoncons/include"
  REQUIRED)
add_library(screen_patch_check_v1 STATIC
  src/input.cpp src/coverage.cpp src/faces.cpp src/field.cpp src/evidence.cpp)
target_include_directories(screen_patch_check_v1 PUBLIC include)
target_include_directories(screen_patch_check_v1 SYSTEM PUBLIC "${PATCH_CHECK_JSON_INCLUDE}")
target_compile_features(screen_patch_check_v1 PUBLIC cxx_std_20)
add_executable(patch_check_stub src/stub.cpp)
target_link_libraries(patch_check_stub PRIVATE screen_patch_check_v1)
foreach(target IN ITEMS screen_patch_check_v1 patch_check_stub)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
  endif()
endforeach()
if(CHIPCAE_BUILD_TESTS)
  enable_testing()
  if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    configure_file(tests/host.in host/CMakeLists.txt @ONLY)
  endif()
  find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
  add_test(NAME screen_patch_check COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/aggregate.py"
    $<TARGET_FILE:patch_check_stub> "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/manifest.json"
    "${CMAKE_CURRENT_BINARY_DIR}/evidence")
  set_tests_properties(screen_patch_check PROPERTIES TIMEOUT 180 LABELS "screen;mesh;tierA;numerical")
endif()
