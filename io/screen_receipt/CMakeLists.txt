cmake_minimum_required(VERSION 3.28)
project(chipcae_screen_receipt LANGUAGES C CXX)

option(CHIPCAE_BUILD_TESTS "Build receipt acceptance tests" ON)
set(SCREEN_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH "Same-tree dependency root")
find_package(HDF5 REQUIRED COMPONENTS C)
if(NOT TARGET jsoncons::jsoncons)
    find_package(jsoncons CONFIG REQUIRED
        PATHS "${SCREEN_REPO_ROOT}/desktop/third_party/jsoncons")
endif()
add_library(chipcae_screen_receipt src/json_codec.cpp src/canonical.cpp src/field.cpp
    src/validation.cpp src/external_sort.cpp src/model.cpp src/audit.cpp
    src/controlled_files.cpp src/hdf_codec.cpp src/structured.cpp src/receipt.cpp
    src/hmm.cpp src/binding.cpp)
add_library(chipcae::screen_receipt ALIAS chipcae_screen_receipt)
target_compile_features(chipcae_screen_receipt PUBLIC cxx_std_20)
# A JSON SDK prefix may also contain unrelated HDF5 headers. Keep the headers
# selected by FindHDF5 ahead of other imported dependency include directories.
target_include_directories(chipcae_screen_receipt SYSTEM BEFORE PUBLIC ${HDF5_INCLUDE_DIRS})
target_include_directories(chipcae_screen_receipt PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${SCREEN_REPO_ROOT}/io/include" "${SCREEN_REPO_ROOT}/core/include")
target_link_libraries(chipcae_screen_receipt PUBLIC jsoncons::jsoncons PRIVATE HDF5::HDF5)
target_compile_options(chipcae_screen_receipt PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
if(CHIPCAE_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    enable_testing()
    add_executable(screen_receipt_fixture_driver tests/fixture_driver.cpp tests/receipt_tests.cpp)
    target_compile_features(screen_receipt_fixture_driver PRIVATE cxx_std_20)
    target_link_libraries(screen_receipt_fixture_driver PRIVATE chipcae_screen_receipt HDF5::HDF5)
    target_include_directories(screen_receipt_fixture_driver PRIVATE "${SCREEN_REPO_ROOT}/io/include")
    target_compile_options(screen_receipt_fixture_driver PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_custom_target(screen_receipt_hmm_regression
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/hmm_package.py"
        "$<TARGET_FILE:screen_receipt_fixture_driver>" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures" "${CMAKE_CURRENT_BINARY_DIR}"
        DEPENDS screen_receipt_fixture_driver VERBATIM)
    add_test(NAME screen_coupling_receipt COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_acceptance.py"
        --driver "$<TARGET_FILE:screen_receipt_fixture_driver>"
        --fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        --output "${CMAKE_CURRENT_BINARY_DIR}/acceptance")
    set_tests_properties(screen_coupling_receipt PROPERTIES LABELS "screen;M5;numerical"
        TIMEOUT 900 ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1;OMP_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1")
    message(STATUS "screen_coupling_receipt: one aggregate, TIMEOUT=900, no skip return code")
endif()
