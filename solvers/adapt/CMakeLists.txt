# Also supports a target-only verification build with the production M2 builders.
# cmake_minimum_required(3.28) must stay inside the standalone guard: the
# repo root requires 3.20, and add_subdirectory(solvers/adapt) from solvers/fem
# would otherwise fail any 3.20–3.27 toolchain at configure.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.28)
    project(chipcae_adapt LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    include(CTest)
    include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/ChipcaeWarnings.cmake)
    set(CHIPCAE_BUILD_TESTS ${BUILD_TESTING})
    set(_chipcae_root ${CMAKE_CURRENT_SOURCE_DIR}/../..)
    # Production cut builders require the ordinary core/background targets.
    set(PROJECT_SOURCE_DIR ${_chipcae_root})
    add_subdirectory(${_chipcae_root}/core ${CMAKE_CURRENT_BINARY_DIR}/core)
    add_subdirectory(${_chipcae_root}/mesh/background ${CMAKE_CURRENT_BINARY_DIR}/mesh_background)
endif()
add_library(chipcae_adapt
    src/estimators.cpp src/stop.cpp src/background.cpp src/m2_recut.cpp
    src/cutcell_geometry.cpp src/cutcell_octree.cpp src/cutcell_polymesh.cpp
    src/cutcell_vem1.cpp src/cutcell_vem2.cpp src/cutcell_pmultigrid.cpp src/cutcell_amg.cpp src/cutcell_sparse.cpp src/cutcell_direct.cpp src/cutcell_quadratic_state.cpp src/cutcell_quadratic_dwr.cpp src/cutcell_coupled_goal.cpp src/cutcell_fine_operator.cpp src/cutcell_indicators.cpp
    src/cutcell_dwr.cpp src/cutcell_enriched.cpp src/cutcell_quadrature.cpp src/cutcell_qoi.cpp src/cutcell_traction.cpp src/cutcell_loop.cpp)
add_library(chipcae::adapt ALIAS chipcae_adapt)
target_compile_features(chipcae_adapt PUBLIC cxx_std_20)
target_include_directories(chipcae_adapt PUBLIC include)
target_link_libraries(chipcae_adapt PUBLIC chipcae_mesh_cut)
chipcae_set_warnings(chipcae_adapt)
if(CHIPCAE_BUILD_TESTS)
    add_subdirectory(tests)
endif()

target_sources(chipcae_adapt PRIVATE src/cutcell_memory_ledger.cpp)
target_sources(chipcae_adapt PRIVATE src/cutcell_apply_profile.cpp)
