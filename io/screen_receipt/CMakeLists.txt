cmake_minimum_required(VERSION 3.28)
project(chipcae_screen_receipt_acceptance LANGUAGES C CXX)

option(CHIPCAE_BUILD_TESTS "Build receipt acceptance tests" ON)
set(SCREEN_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH "Same-tree dependency root")
find_package(HDF5 REQUIRED COMPONENTS C)
find_package(nlohmann_json 3.10 REQUIRED CONFIG)
if(CHIPCAE_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    enable_testing()
    add_executable(screen_receipt_fixture_driver tests/fixture_driver.cpp tests/receipt_tests.cpp)
    target_compile_features(screen_receipt_fixture_driver PRIVATE cxx_std_20)
    target_link_libraries(screen_receipt_fixture_driver PRIVATE HDF5::HDF5 nlohmann_json::nlohmann_json)
    target_include_directories(screen_receipt_fixture_driver PRIVATE "${SCREEN_REPO_ROOT}/io/include")
    target_compile_options(screen_receipt_fixture_driver PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_test(NAME screen_coupling_receipt COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_acceptance.py"
        --driver "$<TARGET_FILE:screen_receipt_fixture_driver>"
        --fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        --output "${CMAKE_CURRENT_BINARY_DIR}/acceptance")
    set_tests_properties(screen_coupling_receipt PROPERTIES LABELS "screen;M5;numerical"
        TIMEOUT 900 ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1;OMP_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1")
    message(STATUS "screen_coupling_receipt: one aggregate, TIMEOUT=900, no skip return code")
endif()
