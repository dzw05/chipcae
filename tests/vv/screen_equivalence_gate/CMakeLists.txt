cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(screen_equivalence_acceptance LANGUAGES NONE)
  enable_testing()
endif()
option(CHIPCAE_BUILD_TESTS "Build acceptance tests" ON)
if(NOT CHIPCAE_BUILD_TESTS)
  message(FATAL_ERROR "This leaf requires CHIPCAE_BUILD_TESTS=ON")
endif()
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
add_custom_target(screen_equivalence_test_syntax ALL
  COMMAND ${Python3_EXECUTABLE} -c "import ast,pathlib; [ast.parse(p.read_text(encoding='utf-8'), filename=str(p)) for p in pathlib.Path(r'${CMAKE_CURRENT_SOURCE_DIR}').rglob('*.py')]"
  VERBATIM)
add_test(NAME screen_vv_equivalence
  COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/acceptance.py
    --out ${CMAKE_CURRENT_BINARY_DIR}/acceptance.json)
set_tests_properties(screen_vv_equivalence PROPERTIES TIMEOUT 300
  LABELS "screen;vv;tierA;numerical")
