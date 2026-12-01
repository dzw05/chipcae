# Also supports a dependency-free, target-only verification build.
# cmake_minimum_required(3.28) must stay inside the standalone guard: the
# repo root requires 3.20, and add_subdirectory(solvers/adapt) from solvers/fem
# would otherwise fail any 3.20–3.27 toolchain at configure.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.28)
    project(chipcae_adapt LANGUAGES CXX)
    include(CTest)
    include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/ChipcaeWarnings.cmake)
    set(CHIPCAE_BUILD_TESTS ${BUILD_TESTING})
endif()
add_library(chipcae_adapt src/estimators.cpp src/stop.cpp src/background.cpp)
add_library(chipcae::adapt ALIAS chipcae_adapt)
target_compile_features(chipcae_adapt PUBLIC cxx_std_20)
target_include_directories(chipcae_adapt PUBLIC include)
chipcae_set_warnings(chipcae_adapt)
if(CHIPCAE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
