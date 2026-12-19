add_executable(chipcae-solve src/main.cpp)
target_link_libraries(chipcae-solve PRIVATE chipcae::core)
chipcae_set_warnings(chipcae-solve)
if(CHIPCAE_ENABLE_JSONCONS)
    find_package(yaml-cpp QUIET)
    if(NOT TARGET yaml-cpp::yaml-cpp)
        include(FetchContent)
        set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(yaml-cpp URL https://github.com/jbeder/yaml-cpp/archive/refs/tags/0.8.0.tar.gz
            URL_HASH SHA256=fbe74bbdcee21d656715688706da3c8becfd946d92cd44705cc6098bb23b3a16)
        # yaml-cpp 0.8.0 declares cmake_minimum_required < 3.5, rejected by CMake 4 on CI.
        set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
        FetchContent_MakeAvailable(yaml-cpp)
        unset(CMAKE_POLICY_VERSION_MINIMUM)
    endif()
    add_library(chipcae_solve_inputs src/case_loader.cpp src/mesh_setup.cpp)
    target_include_directories(chipcae_solve_inputs PUBLIC include PRIVATE ${PROJECT_SOURCE_DIR}/schema/src)
    target_compile_definitions(chipcae_solve_inputs PRIVATE
        CHIPCAE_MATERIAL_SCHEMA="material/schema/material.v1.schema.json"
        CHIPCAE_STACK_SCHEMA="schema/stack-0.2.schema.json")
    target_link_libraries(chipcae_solve_inputs PUBLIC chipcae_stack chipcae_mesh_background chipcae_mesh_cut jsoncons yaml-cpp::yaml-cpp)
    chipcae_set_warnings(chipcae_solve_inputs)
    target_link_libraries(chipcae-solve PRIVATE chipcae_solve_inputs)
    target_compile_definitions(chipcae-solve PRIVATE CHIPCAE_SOLVE_INPUTS=1)
endif()

# mfem.hpp includes the installed MFEM configuration (including MFEM_USE_CUDA).
if(CHIPCAE_ENABLE_MFEM)
    target_link_libraries(chipcae-solve PRIVATE mfem)
    target_compile_definitions(chipcae-solve PRIVATE CHIPCAE_SOLVE_MFEM=1)
endif()

if(CHIPCAE_ENABLE_JSONCONS AND CHIPCAE_ENABLE_MFEM AND CHIPCAE_ENABLE_MPI AND CHIPCAE_ENABLE_HDF5)
    if(NOT MFEM_USE_PETSC)
        message(FATAL_ERROR "chipcae-solve requires MFEM built with PETSc support")
    endif()
    add_library(chipcae_solve_k1_stop STATIC src/k1_stop.cpp)
    target_include_directories(chipcae_solve_k1_stop PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_options(chipcae_solve_k1_stop PRIVATE
        $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>
        $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-fno-fast-math>)
    set_target_properties(chipcae_solve_k1_stop PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    chipcae_set_warnings(chipcae_solve_k1_stop)
    add_library(chipcae_solve_backend STATIC src/pipeline.cpp src/fvm_pipeline.cpp)
    target_link_libraries(chipcae_solve_backend PUBLIC chipcae_solve_inputs chipcae::fvm chipcae::io chipcae::fem)
    target_link_libraries(chipcae_solve_backend PRIVATE chipcae_solve_k1_stop)
    if(TARGET chipcae::fvm_elastic)
        target_link_libraries(chipcae_solve_backend PUBLIC chipcae::fvm_elastic)
    endif()
    target_include_directories(chipcae_solve_backend PRIVATE ${PROJECT_SOURCE_DIR}/schema/src ${PROJECT_SOURCE_DIR}/material/include)
    # MFEM_USE_METIS comes from MFEMConfig. METIS_NodeND is linked here, not
    # picked up accidentally from libmfem. Without METIS the solver uses PETSc ND.
    if(MFEM_USE_METIS)
        find_path(CHIPCAE_SOLVE_METIS_INCLUDE_DIR NAMES metis.h)
        find_library(CHIPCAE_SOLVE_METIS_LIBRARY NAMES metis)
        if(NOT CHIPCAE_SOLVE_METIS_INCLUDE_DIR OR NOT CHIPCAE_SOLVE_METIS_LIBRARY)
            message(FATAL_ERROR
                "MFEM_USE_METIS is ON but METIS was not found. Set METIS_ROOT or CMAKE_PREFIX_PATH to the deps prefix that provides metis.h and libmetis.")
        endif()
        message(STATUS "chipcae-solve METIS include: ${CHIPCAE_SOLVE_METIS_INCLUDE_DIR}")
        message(STATUS "chipcae-solve METIS library: ${CHIPCAE_SOLVE_METIS_LIBRARY}")
        message(STATUS "chipcae-solve LAPACK/BLAS: petscblaslapack.h LAPACKpotrf_ BLAStrsm_ BLASsyrk_ BLASgemv_ BLASaxpy_ via PETSc")
        target_include_directories(chipcae_solve_backend PRIVATE ${CHIPCAE_SOLVE_METIS_INCLUDE_DIR})
        target_link_libraries(chipcae_solve_backend PUBLIC ${CHIPCAE_SOLVE_METIS_LIBRARY})
    endif()
    chipcae_set_warnings(chipcae_solve_backend)
    target_link_libraries(chipcae-solve PRIVATE chipcae_solve_backend)
    target_compile_definitions(chipcae-solve PRIVATE CHIPCAE_SOLVE_BACKEND=1)
    if(CHIPCAE_BUILD_TESTS)
        # A new test target builds the exact product CLI/backend without asking
        # the task's bounded build to build any unrelated executable.
        add_executable(chipcae_test_product_cli src/main.cpp)
        target_link_libraries(chipcae_test_product_cli PRIVATE chipcae_solve_backend)
        target_compile_definitions(chipcae_test_product_cli PRIVATE CHIPCAE_SOLVE_INPUTS=1 CHIPCAE_SOLVE_MFEM=1 CHIPCAE_SOLVE_BACKEND=1)
        chipcae_set_warnings(chipcae_test_product_cli)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_test(NAME solve_product_cli COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/solve/product/test_product_cli.py $<TARGET_FILE:chipcae_test_product_cli>)
        set_tests_properties(solve_product_cli PROPERTIES TIMEOUT 120 LABELS "solve;numerical;tierA;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

        if(CHIPCAE_ENABLE_KOKKOS)
            add_test(NAME solve_kokkos_product_entry
                COMMAND ${Python3_EXECUTABLE}
                ${PROJECT_SOURCE_DIR}/tests/solve/product/test_kokkos_entry.py
                $<TARGET_FILE:chipcae-solve>)
            set_tests_properties(solve_kokkos_product_entry PROPERTIES
                TIMEOUT 120 LABELS "solve;numerical;tierA;module;owner:M3")
        endif()

        add_executable(chipcae_test_rb1_trace_phase_dispatch ${PROJECT_SOURCE_DIR}/tests/solve/product/test_rb1_trace_phase_dispatch.cpp)
        target_include_directories(chipcae_test_rb1_trace_phase_dispatch PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${PROJECT_SOURCE_DIR}/solvers/fvm/tests
            ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
        # The FVM backend exports the laminate headers even when Kokkos is unavailable.
        target_link_libraries(chipcae_test_rb1_trace_phase_dispatch PRIVATE
            chipcae_solve_backend $<TARGET_NAME_IF_EXISTS:chipcae_material>)
        chipcae_set_warnings(chipcae_test_rb1_trace_phase_dispatch)
        add_test(NAME solve_rb1_trace_phase_dispatch COMMAND chipcae_test_rb1_trace_phase_dispatch)
        set_tests_properties(solve_rb1_trace_phase_dispatch PROPERTIES TIMEOUT 120 LABELS "solve;numerical;tierA;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

        add_test(NAME solve_femvem_solid_case_linear COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/solve/product/test_femvem_solid_case_linear.py $<TARGET_FILE:chipcae_test_product_cli>)
        set_tests_properties(solve_femvem_solid_case_linear PROPERTIES TIMEOUT 120 LABELS "solve;numerical;tierA;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

        add_test(NAME solve_femvem_true_residual
            COMMAND ${Python3_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/tests/solve/product/test_femvem_true_residual.py
            $<TARGET_FILE:chipcae_test_product_cli>)
        set_tests_properties(solve_femvem_true_residual PROPERTIES
            TIMEOUT 120 LABELS "solve;vem;numerical;tierA;module;owner:M3"
            ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

        add_test(NAME solve_rb1_symmetric_thermal_warpage_chain
            COMMAND ${Python3_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/tests/solve/product/test_rb1_symmetric_thermal_warpage_chain.py
            $<TARGET_FILE:chipcae_test_product_cli>)
        set_tests_properties(solve_rb1_symmetric_thermal_warpage_chain PROPERTIES
            TIMEOUT 120 LABELS "solve;numerical;tierA;module;owner:M3"
            ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
    endif()
endif()

if(TARGET chipcae_solve_inputs)
    # Relative to the executable directory, including multi-config output directories.
    file(RELATIVE_PATH _chipcae_source_relative "${CMAKE_CURRENT_BINARY_DIR}" "${PROJECT_SOURCE_DIR}")
    target_compile_definitions(chipcae_solve_inputs PRIVATE
        CHIPCAE_SOURCE_RELATIVE="$<IF:$<BOOL:${CMAKE_CONFIGURATION_TYPES}>,../,>${_chipcae_source_relative}")
    target_include_directories(chipcae_solve_inputs PRIVATE ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src)
endif()

# Area/eta helper is header-only and must run in PR CI (no MFEM required).
if(CHIPCAE_BUILD_TESTS)
    add_executable(chipcae_test_product_footprint_area
        ${PROJECT_SOURCE_DIR}/tests/solve/product/test_footprint_area.cpp)
    target_include_directories(chipcae_test_product_footprint_area PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_features(chipcae_test_product_footprint_area PRIVATE cxx_std_20)
    chipcae_set_warnings(chipcae_test_product_footprint_area)
    add_test(NAME solve_product_footprint_area COMMAND chipcae_test_product_footprint_area)
    set_tests_properties(solve_product_footprint_area PROPERTIES
        TIMEOUT 30 LABELS "solve;numerical;tierA;module;owner:M3")
endif()
