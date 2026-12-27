cmake_minimum_required(VERSION 3.20)
project(ScreenAccountCheck LANGUAGES CXX)
option(CHIPCAE_BUILD_TESTS "Build offline acceptance tests" ON)
set(SCREEN_ACCOUNT_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." CACHE PATH "Repository providing jsoncons headers")
find_path(SCREEN_ACCOUNT_JSON_INCLUDE jsoncons/json.hpp
  HINTS "${SCREEN_ACCOUNT_REPO_ROOT}/desktop/third_party/jsoncons/include" REQUIRED)
add_library(screen_account_check STATIC src/check.cpp src/fixture.cpp src/accounting.cpp src/report.cpp)
add_executable(screen_account_check_cli src/main.cpp)
target_link_libraries(screen_account_check_cli PRIVATE screen_account_check)
target_include_directories(screen_account_check PUBLIC include)
target_include_directories(screen_account_check SYSTEM PUBLIC "${SCREEN_ACCOUNT_JSON_INCLUDE}")
target_compile_features(screen_account_check PUBLIC cxx_std_20)
foreach(account_target screen_account_check screen_account_check_cli)
if(MSVC)
  target_compile_options(${account_target} PRIVATE /W4 /WX)
else()
  target_compile_options(${account_target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
endforeach()
if(CHIPCAE_BUILD_TESTS)
  enable_testing()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME screen_account_check
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cases.py
      $<TARGET_FILE:screen_account_check_cli> ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cases.json)
  add_test(NAME screen_account_check_review_regressions
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/review_regressions.py
      $<TARGET_FILE:screen_account_check_cli> ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cases.json)
  add_test(NAME screen_account_check_review_physics
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/review_physics.py
      $<TARGET_FILE:screen_account_check_cli> ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cases.json)
  set_tests_properties(screen_account_check_review_physics PROPERTIES TIMEOUT 120 LABELS "screen;M3;tierA;numerical")
  set_tests_properties(screen_account_check_review_regressions PROPERTIES TIMEOUT 120 LABELS "screen;M3;tierA;numerical")
  set_tests_properties(screen_account_check PROPERTIES TIMEOUT 120 LABELS "screen;M3;tierA;numerical")
endif()

if(CHIPCAE_BUILD_TESTS)
  add_test(NAME screen_account_check_review_r3
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/review_r3.py
      $<TARGET_FILE:screen_account_check_cli>)
  set_tests_properties(screen_account_check_review_r3 PROPERTIES TIMEOUT 120 LABELS "screen;M3;tierA;numerical")
  add_test(NAME screen_account_check_review_r4
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/review_r4.py
      $<TARGET_FILE:screen_account_check_cli>)
  set_tests_properties(screen_account_check_review_r4 PROPERTIES TIMEOUT 120 LABELS "screen;M3;tierA;numerical")
endif()
