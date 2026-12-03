add_library(chipcae_fem
    src/thermal_stress.cpp
)
add_library(chipcae::fem ALIAS chipcae_fem)

target_include_directories(chipcae_fem
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(chipcae_fem PUBLIC chipcae::core chipcae::mesh)
chipcae_set_warnings(chipcae_fem)

if(CHIPCAE_ENABLE_MFEM)
    target_sources(chipcae_fem PRIVATE src/cut_fem_assembly.cpp src/ghost_penalty.cpp)
    target_link_libraries(chipcae_fem PUBLIC mfem chipcae_mesh_cut)
    target_compile_definitions(chipcae_fem PUBLIC CHIPCAE_ENABLE_MFEM=1)
endif()

if(CHIPCAE_ENABLE_MFEM AND MFEM_USE_PETSC)
    target_sources(chipcae_fem PRIVATE src/column_gmg.cpp)
    target_compile_definitions(chipcae_fem PUBLIC CHIPCAE_FEM_COLUMN_GMG=1)
    target_sources(chipcae_fem PRIVATE src/batched_dense_lu.cpp)
    target_sources(chipcae_fem PRIVATE src/colagg.cpp)
    find_package(OpenMP COMPONENTS CXX)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(chipcae_fem PRIVATE OpenMP::OpenMP_CXX)
    endif()

    if(CHIPCAE_BUILD_TESTS)
        add_executable(chipcae_test_colagg tests/colagg.cpp)
        target_include_directories(chipcae_test_colagg PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(chipcae_test_colagg PRIVATE chipcae::fem mfem MPI::MPI_CXX)
        chipcae_set_warnings(chipcae_test_colagg)
        add_test(NAME solve_colagg_maps COMMAND chipcae_test_colagg maps)
        add_test(NAME solve_colagg_rbm COMMAND chipcae_test_colagg rbm)
        add_test(NAME solve_colagg_rap_spd COMMAND chipcae_test_colagg rap-spd)
        add_test(NAME solve_colagg_galerkin_equiv COMMAND chipcae_test_colagg galerkin-equiv)
        add_test(NAME solve_colagg_analytic COMMAND chipcae_test_colagg analytic)
        add_test(NAME solve_colagg_ar_scan COMMAND chipcae_test_colagg ar-scan
            --out ${CMAKE_CURRENT_BINARY_DIR}/colagg-ar-scan)
        add_test(NAME solve_colagg_compare_3level COMMAND chipcae_test_colagg compare-3level
            --out ${CMAKE_CURRENT_BINARY_DIR}/colagg-compare-3level)
        set_tests_properties(solve_colagg_maps solve_colagg_rbm solve_colagg_rap_spd
            solve_colagg_galerkin_equiv solve_colagg_analytic solve_colagg_ar_scan
            solve_colagg_compare_3level PROPERTIES
            TIMEOUT 900 LABELS "numerical"
            ENVIRONMENT "OMP_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1")
        set_tests_properties(solve_colagg_ar_scan solve_colagg_compare_3level PROPERTIES
            RUN_SERIAL TRUE)

        add_executable(chipcae_test_gmg_batched_lu tests/batched_dense_lu.cpp)
        target_include_directories(chipcae_test_gmg_batched_lu PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(chipcae_test_gmg_batched_lu PRIVATE chipcae::fem)
        if(OpenMP_CXX_FOUND)
            target_link_libraries(chipcae_test_gmg_batched_lu PRIVATE OpenMP::OpenMP_CXX)
            target_compile_definitions(chipcae_test_gmg_batched_lu PRIVATE CHIPCAE_TEST_EXPECT_OPENMP=1)
        endif()
        chipcae_set_warnings(chipcae_test_gmg_batched_lu)
        add_test(NAME solve_gmg_batched_lu COMMAND chipcae_test_gmg_batched_lu)
        set_tests_properties(solve_gmg_batched_lu PROPERTIES
            TIMEOUT 120 LABELS "gmg;numerical" ENVIRONMENT "OPENBLAS_NUM_THREADS=1")
    endif()
endif()
