cmake_minimum_required(VERSION 3.20)
project(ScreenSolveAuditAcceptance LANGUAGES C CXX)
option(CHIPCAE_BUILD_TESTS "Build audit acceptance tests" ON)
if(CHIPCAE_BUILD_TESTS)
  enable_testing()
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  find_package(HDF5 REQUIRED COMPONENTS C)
  execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import h5py, numpy"
                  RESULT_VARIABLE audit_python_status)
  if(NOT audit_python_status EQUAL 0)
    message(FATAL_ERROR "Audit independent reader requires h5py and numpy")
  endif()
  add_executable(screen_audit_test_bridge tests/bridge_stub.cpp)
  target_compile_features(screen_audit_test_bridge PRIVATE cxx_std_20)
  target_compile_options(screen_audit_test_bridge PRIVATE -Wall -Wextra -Wpedantic -Werror)
  add_test(NAME screen_solve_audit COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/aggregate.py"
    "$<TARGET_FILE:screen_audit_test_bridge>" "${CMAKE_CURRENT_BINARY_DIR}/evidence")
  set_tests_properties(screen_solve_audit PROPERTIES TIMEOUT 120
    LABELS "screen;struct_thermal;owner:M3;tierA;numerical")
endif()
