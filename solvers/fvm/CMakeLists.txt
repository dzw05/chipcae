option(CHIPCAE_FVM_FORCE_NO_HYPRE "build FVM as if PETSc had no hypre" OFF)

add_library(chipcae_fvm
    src/conjugate_heat_transfer.cpp
)
add_library(chipcae::fvm ALIAS chipcae_fvm)

target_include_directories(chipcae_fvm
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(chipcae_fvm PUBLIC chipcae::core chipcae::mesh)
chipcae_set_warnings(chipcae_fvm)
if(CHIPCAE_FVM_FORCE_NO_HYPRE)
    target_compile_definitions(chipcae_fvm PUBLIC CHIPCAE_FVM_FORCE_NO_HYPRE=1)
endif()

if(CHIPCAE_ENABLE_MFEM AND MFEM_USE_PETSC)
    # Compile only; use the same transitive PETSc headers as the solver.
    function(_chipcae_fvm_hypre_capability)
        include(CMakePushCheckState)
        include(CheckCXXSourceCompiles)
        cmake_push_check_state(RESET)
        set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
        set(CMAKE_REQUIRED_LIBRARIES mfem)
        # Reconfiguration may supply a different PETSc through the MFEM target.
        unset(_chipcae_fvm_petsc_have_hypre CACHE)
        check_cxx_source_compiles("#include <petscconf.h>
            #ifndef PETSC_HAVE_HYPRE
            #error PETSc has no hypre
            #endif
            int main() { return 0; }" _chipcae_fvm_petsc_have_hypre)
        cmake_pop_check_state()
        set(_native 0)
        set(_effective 0)
        if(_chipcae_fvm_petsc_have_hypre)
            set(_native 1)
            if(NOT CHIPCAE_FVM_FORCE_NO_HYPRE)
                set(_effective 1)
            endif()
        endif()
        set_property(TARGET chipcae_fvm PROPERTY CHIPCAE_FVM_HAVE_HYPRE ${_effective})
        message(STATUS "chipcae: FVM native PETSC_HAVE_HYPRE=${_native}")
        if(CHIPCAE_FVM_FORCE_NO_HYPRE)
            message(STATUS "chipcae: FVM thermal default PC = gamg (fallback: CHIPCAE_FVM_FORCE_NO_HYPRE)")
        elseif(_effective)
            message(STATUS "chipcae: FVM thermal default PC = hypre (PETSC_HAVE_HYPRE=${_native})")
        else()
            message(STATUS "chipcae: FVM thermal default PC = gamg (PETSC_HAVE_HYPRE=${_native})")
        endif()
    endfunction()
    _chipcae_fvm_hypre_capability()

    # PETSc headers and link dependencies are supplied by the MFEM target.
    target_sources(chipcae_fvm PRIVATE
        src/grid.cpp src/thermal.cpp src/mfd_local.cpp src/hybrid_local.cpp src/temperature_map.cpp)
    target_link_libraries(chipcae_fvm PUBLIC mfem chipcae_mesh_cut)
    target_include_directories(chipcae_fvm PUBLIC ${PROJECT_SOURCE_DIR}/material/include)
    target_compile_definitions(chipcae_fvm PUBLIC CHIPCAE_FVM_THERMAL=1)

    if(CHIPCAE_BUILD_TESTS)
        foreach(_case thermal thermal_cut thermal_concave temperature_map)
            set(_target chipcae_test_fvm_${_case})
            add_executable(${_target} tests/test_fvm_${_case}.cpp)
            target_include_directories(${_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
            target_link_libraries(${_target} PRIVATE chipcae::fvm)
            chipcae_set_warnings(${_target})
        endforeach()
        add_executable(chipcae_test_fvm_grid_partial_shared_face
            tests/test_fvm_grid_partial_shared_face.cpp)
        target_include_directories(chipcae_test_fvm_grid_partial_shared_face
            PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(chipcae_test_fvm_grid_partial_shared_face PRIVATE chipcae::fvm)
        target_compile_definitions(chipcae_test_fvm_grid_partial_shared_face PRIVATE
            CHIPCAE_PSF_FIXTURE_ROOT="${PROJECT_SOURCE_DIR}/tests/contract/fixtures/cutgeom-nc-1.0")
        chipcae_set_warnings(chipcae_test_fvm_grid_partial_shared_face)
        add_test(NAME solve_fvm_grid_partial_shared_face
            COMMAND chipcae_test_fvm_grid_partial_shared_face)
        set_tests_properties(solve_fvm_grid_partial_shared_face PROPERTIES
            LABELS "solve;numerical;fvm" TIMEOUT 600
            ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
        # Manual pressure scan: buildable, but deliberately outside CTest/CI.
        add_executable(chipcae_fvm_thermal_stress tests/test_fvm_thermal_stress.cpp)
        target_include_directories(chipcae_fvm_thermal_stress
            PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(chipcae_fvm_thermal_stress PRIVATE chipcae::fvm)
        chipcae_set_warnings(chipcae_fvm_thermal_stress)
        add_test(NAME solve_fvm_thermal COMMAND chipcae_test_fvm_thermal)
        add_test(NAME solve_fvm_thermal_cut COMMAND chipcae_test_fvm_thermal_cut)
        set_tests_properties(solve_fvm_thermal solve_fvm_thermal_cut PROPERTIES
            LABELS "fvm;numerical" TIMEOUT 600)
        add_test(NAME solve_fvm_thermal_concave COMMAND chipcae_test_fvm_thermal_concave)
        add_test(NAME solve_fvm_temperature_map COMMAND chipcae_test_fvm_temperature_map)
        set_tests_properties(solve_fvm_thermal_concave solve_fvm_temperature_map PROPERTIES
            LABELS "solve;numerical;fvm" TIMEOUT 600
            ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
        if(CHIPCAE_ENABLE_MPI)
            add_test(NAME solve_fvm_thermal_np2
                COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 2 ${MPIEXEC_PREFLAGS}
                    $<TARGET_FILE:chipcae_test_fvm_thermal> --mpi-only ${MPIEXEC_POSTFLAGS})
            set_tests_properties(solve_fvm_thermal_np2 PROPERTIES
                LABELS "fvm;numerical" TIMEOUT 600 PROCESSORS 2)
        endif()
    endif()
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/elastic/CMakeLists.txt)
    add_subdirectory(elastic)
endif()

# Separate backend. Only its comparison test links the legacy hybrid solver.
if(TARGET Kokkos::kokkos)
    add_subdirectory(../struct_thermal "${CMAKE_CURRENT_BINARY_DIR}/../struct_thermal")
endif()
