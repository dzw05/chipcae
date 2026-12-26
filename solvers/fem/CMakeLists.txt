add_library(chipcae_fem
    src/thermal_stress.cpp
)
add_library(chipcae::fem ALIAS chipcae_fem)

# Module-private k=2 assembly is independent of a particular linear solver.
target_sources(chipcae_fem PRIVATE src/vem_prism_k2.cpp src/vem_k2_wire.cpp src/vem_k2_solve.cpp)
target_include_directories(chipcae_fem PRIVATE ${PROJECT_SOURCE_DIR}/schema/include)

if(CHIPCAE_BUILD_TESTS)
    add_executable(chipcae_test_vem_k2 tests/vem_k2.cpp)
    target_include_directories(chipcae_test_vem_k2 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/schema/include)
    target_link_libraries(chipcae_test_vem_k2 PRIVATE chipcae::fem)
    chipcae_set_warnings(chipcae_test_vem_k2)
    foreach(_mode patch trace traction hole_rate hole_solve kirsch solve errors)
        add_test(NAME solve_vem_k2_${_mode} COMMAND chipcae_test_vem_k2 ${_mode})
        set_tests_properties(solve_vem_k2_${_mode} PROPERTIES
            TIMEOUT 120 LABELS "vem;k2;numerical;tierA")
    endforeach()
endif()

target_include_directories(chipcae_fem
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(chipcae_fem PUBLIC chipcae::core chipcae::mesh)
chipcae_set_warnings(chipcae_fem)

if(CHIPCAE_ENABLE_MFEM)
    target_sources(chipcae_fem PRIVATE src/cut_fem_assembly.cpp src/ghost_penalty.cpp
        src/vem_prism.cpp)
    target_link_libraries(chipcae_fem PUBLIC mfem chipcae_mesh_cut)
    target_compile_definitions(chipcae_fem PUBLIC CHIPCAE_ENABLE_MFEM=1)

    if(CHIPCAE_BUILD_TESTS)
        add_executable(chipcae_test_vem_prism tests/vem_prism.cpp)
        target_include_directories(chipcae_test_vem_prism PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(chipcae_test_vem_prism PRIVATE chipcae::fem)
        chipcae_set_warnings(chipcae_test_vem_prism)
        foreach(_vem_case patch rigid spd thermal ordering trace invalid)
            add_test(NAME solve_vem_prism_${_vem_case}
                COMMAND chipcae_test_vem_prism ${_vem_case})
            set_tests_properties(solve_vem_prism_${_vem_case} PROPERTIES
                TIMEOUT 120 LABELS "solve;vem;numerical" ENVIRONMENT "OPENBLAS_NUM_THREADS=1")
        endforeach()
    endif()
endif()

if(CHIPCAE_ENABLE_MFEM AND MFEM_USE_PETSC)
    target_sources(chipcae_fem PRIVATE src/column_gmg.cpp src/vem_prism_hybrid.cpp src/product_thermoelastic.cpp)
    target_link_libraries(chipcae_fem PUBLIC chipcae::fvm)
    target_compile_definitions(chipcae_fem PUBLIC CHIPCAE_FEM_COLUMN_GMG=1)
    target_sources(chipcae_fem PRIVATE src/batched_dense_lu.cpp)
    target_sources(chipcae_fem PRIVATE src/colgmg_highar.cpp)
    find_package(LAPACK REQUIRED)
    target_link_libraries(chipcae_fem PRIVATE LAPACK::LAPACK)
    find_package(OpenMP COMPONENTS CXX)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(chipcae_fem PRIVATE OpenMP::OpenMP_CXX)
    endif()

    if(CHIPCAE_BUILD_TESTS)
        add_executable(chipcae_test_colgmg_highar tests/colgmg_highar.cpp)
        target_include_directories(chipcae_test_colgmg_highar PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(chipcae_test_colgmg_highar PRIVATE chipcae::fem mfem MPI::MPI_CXX)
        chipcae_set_warnings(chipcae_test_colgmg_highar)
        add_test(NAME solve_colgmg_highar_maps COMMAND chipcae_test_colgmg_highar maps)
        add_test(NAME solve_colgmg_highar_rbm COMMAND chipcae_test_colgmg_highar rbm)
        add_test(NAME solve_colgmg_highar_rap_spd COMMAND chipcae_test_colgmg_highar rap-spd)
        add_test(NAME solve_colgmg_highar_analytic COMMAND chipcae_test_colgmg_highar analytic)
        add_test(NAME solve_colgmg_highar_ar_scan
            COMMAND chipcae_test_colgmg_highar ar-scan --out ${CMAKE_CURRENT_BINARY_DIR}/colgmg-highar-ar-scan)
        set_tests_properties(
            solve_colgmg_highar_maps solve_colgmg_highar_rbm solve_colgmg_highar_rap_spd
            solve_colgmg_highar_analytic solve_colgmg_highar_ar_scan PROPERTIES
            TIMEOUT 900 LABELS "numerical" ENVIRONMENT "OMP_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1")

        add_executable(chipcae_ls_b2_q2 tests/ls_b2/ls_b2_q2.cpp)
        target_include_directories(chipcae_ls_b2_q2 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(chipcae_ls_b2_q2 PRIVATE chipcae::fem mfem MPI::MPI_CXX)
        chipcae_set_warnings(chipcae_ls_b2_q2)
        if(NOT Python3_EXECUTABLE)
            find_package(Python3 COMPONENTS Interpreter REQUIRED)
        endif()
        add_test(NAME solve_ls_b2_selftest_transfer COMMAND chipcae_ls_b2_q2 --selftest transfer)
        add_test(NAME solve_ls_b2_selftest_rbm COMMAND chipcae_ls_b2_q2 --selftest rbm)
        add_test(NAME solve_ls_b2_selftest_rhs COMMAND chipcae_ls_b2_q2 --selftest lineartemp-rhs)
        add_test(NAME solve_ls_b2_small COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/ls_b2/run_ls_b2.py
            $<TARGET_FILE:chipcae_ls_b2_q2> --out ${CMAKE_CURRENT_BINARY_DIR}/ls_b2_small --small)
        set_tests_properties(solve_ls_b2_selftest_transfer solve_ls_b2_selftest_rbm
            solve_ls_b2_selftest_rhs solve_ls_b2_small PROPERTIES
            TIMEOUT 300 LABELS "numerical")
        add_test(NAME solve_ls_b2_gamg_zeropivot_diag COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/ls_b2/diag_gamg.py
            $<TARGET_FILE:chipcae_ls_b2_q2> --out ${CMAKE_CURRENT_BINARY_DIR}/ls_b2_gamg_diag --check)
        set_tests_properties(solve_ls_b2_gamg_zeropivot_diag PROPERTIES
            TIMEOUT 300 LABELS "numerical")
        set_tests_properties(solve_ls_b2_small solve_ls_b2_gamg_zeropivot_diag PROPERTIES
            RUN_SERIAL TRUE)
        add_test(NAME solve_ls_b2_runner_acceptance COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/ls_b2/run_ls_b2.py --test-runner)
        set_tests_properties(solve_ls_b2_runner_acceptance PROPERTIES
            TIMEOUT 120 LABELS "numerical")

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

        # Only these cases call the PETSc hybrid solver path.
        target_compile_definitions(chipcae_test_vem_prism PRIVATE CHIPCAE_TEST_VEM_PETSC=1)
        foreach(_vem_case hex27_patch pcg_amg traction)
            add_test(NAME solve_vem_prism_${_vem_case}
                COMMAND chipcae_test_vem_prism ${_vem_case})
            set_tests_properties(solve_vem_prism_${_vem_case} PROPERTIES
                TIMEOUT 120 LABELS "solve;vem;numerical" ENVIRONMENT "OPENBLAS_NUM_THREADS=1")
        endforeach()
    endif()
endif()

# Standalone adaptive estimators and private background/recut adapter.
add_subdirectory(../adapt ${CMAKE_CURRENT_BINARY_DIR}/adapt)

if(CHIPCAE_ENABLE_MFEM AND MFEM_USE_PETSC AND CHIPCAE_BUILD_TESTS)
    add_executable(chipcae_test_fem_thin_column_smoother tests/fem_thin_column_smoother.cpp)
    target_include_directories(chipcae_test_fem_thin_column_smoother PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_fem_thin_column_smoother PRIVATE
        chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_fem_thin_column_smoother)
    add_test(NAME solve_fem_thin_column_smoother COMMAND chipcae_test_fem_thin_column_smoother)
    set_tests_properties(solve_fem_thin_column_smoother PROPERTIES
        LABELS "solve;numerical;module;owner:M3" TIMEOUT 600
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

    # The hook copy emits only the test entry and TU-local implementation. Normal
    # external entries remain in chipcae_fem, so both static and shared links are safe.
    add_executable(chipcae_test_vem_thin_amg
        tests/vem_thin_amg.cpp src/product_thermoelastic.cpp)
    target_compile_definitions(chipcae_test_vem_thin_amg PRIVATE CHIPCAE_FEM_TEST_HOOKS=1)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(chipcae_test_vem_thin_amg PRIVATE OpenMP::OpenMP_CXX)
    endif()
    target_include_directories(chipcae_test_vem_thin_amg PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/schema/include
        ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/include ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src
        ${PROJECT_SOURCE_DIR}/io/include ${PROJECT_SOURCE_DIR}/material/include
        ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_vem_thin_amg PRIVATE
        chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_vem_thin_amg)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME vem_restart_premise_probe
        COMMAND chipcae_test_vem_thin_amg restart_premise_probe)
    set_tests_properties(vem_restart_premise_probe PROPERTIES
        LABELS "solve;numerical;module;owner:M3" TIMEOUT 600
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
    foreach(_boundary between_gates_rejected restart_budget_exhausted zero_rhs_named gate_boundary_synthetic)
        if(_boundary STREQUAL "zero_rhs_named")
            set(_boundary_name vem_zero_rhs_named_thermal_synthetic)
        else()
            set(_boundary_name vem_true_residual_${_boundary}_thermal_synthetic)
        endif()
        if(_boundary STREQUAL "restart_budget_exhausted")
            set(_boundary_target chipcae_test_vem_restart_boundary)
        else()
            set(_boundary_target chipcae_test_vem_thin_amg)
        endif()
        add_test(NAME ${_boundary_name} COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/vem_boundary_gate.py
            $<TARGET_FILE:${_boundary_target}> ${_boundary})
        set_tests_properties(${_boundary_name} PROPERTIES
            LABELS "solve;numerical;module;owner:M3" TIMEOUT 600
            ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
    endforeach()
    foreach(_mode diag options sym_spd lu_ref amg_record vem_rtol)
        add_test(NAME solve_vem_thin_amg_${_mode} COMMAND chipcae_test_vem_thin_amg ${_mode})
        set_tests_properties(solve_vem_thin_amg_${_mode} PROPERTIES
            LABELS "solve;numerical;module;owner:M3" TIMEOUT 600
            ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
    endforeach()

    add_executable(chipcae_test_product_thermoelastic ${PROJECT_SOURCE_DIR}/tests/solve/product/test_thermoelastic.cpp)
    target_include_directories(chipcae_test_product_thermoelastic PRIVATE ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_product_thermoelastic PRIVATE chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_thermoelastic)
    add_test(NAME solve_product_thermoelastic COMMAND chipcae_test_product_thermoelastic)
    set_tests_properties(solve_product_thermoelastic PROPERTIES TIMEOUT 120 LABELS "solve;numerical;tierA;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

    add_executable(chipcae_test_product_vem_k1_cut_rate
        ${PROJECT_SOURCE_DIR}/tests/solve/product/test_vem_k1_cut_rate.cpp)
    target_include_directories(chipcae_test_product_vem_k1_cut_rate PRIVATE
        ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_product_vem_k1_cut_rate PRIVATE
        chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_vem_k1_cut_rate)
    add_test(NAME solve_product_vem_k1_cut_rate COMMAND chipcae_test_product_vem_k1_cut_rate)
    set_tests_properties(solve_product_vem_k1_cut_rate PROPERTIES
        TIMEOUT 300 LABELS "solve;vem;numerical;module;owner:M3"
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

    add_executable(chipcae_test_product_vem_interface_slave
        ${PROJECT_SOURCE_DIR}/tests/solve/product/test_vem_interface_slave.cpp)
    target_include_directories(chipcae_test_product_vem_interface_slave PRIVATE
        ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_product_vem_interface_slave PRIVATE
        chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_vem_interface_slave)
    add_test(NAME solve_product_vem_interface_slave COMMAND chipcae_test_product_vem_interface_slave)
    set_tests_properties(solve_product_vem_interface_slave PROPERTIES
        TIMEOUT 120 LABELS "solve;vem;numerical;tierA;module;owner:M3"
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

    add_executable(chipcae_test_product_vem_k1_cut_thermal_warpage_rate
        ${PROJECT_SOURCE_DIR}/tests/solve/product/test_vem_k1_cut_thermal_warpage_rate.cpp)
    target_include_directories(chipcae_test_product_vem_k1_cut_thermal_warpage_rate PRIVATE
        ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_product_vem_k1_cut_thermal_warpage_rate PRIVATE
        chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_vem_k1_cut_thermal_warpage_rate)
    add_test(NAME solve_product_vem_k1_cut_thermal_warpage_rate
        COMMAND chipcae_test_product_vem_k1_cut_thermal_warpage_rate)
    set_tests_properties(solve_product_vem_k1_cut_thermal_warpage_rate PROPERTIES
        TIMEOUT 300 LABELS "solve;vem;numerical;module;owner:M3"
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

    add_executable(chipcae_test_product_vem_k1_cut_bimetal_warpage_rate
        ${PROJECT_SOURCE_DIR}/tests/solve/product/test_vem_k1_cut_bimetal_warpage_rate.cpp)
    target_include_directories(chipcae_test_product_vem_k1_cut_bimetal_warpage_rate PRIVATE
        ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_product_vem_k1_cut_bimetal_warpage_rate PRIVATE
        chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_vem_k1_cut_bimetal_warpage_rate)
    add_test(NAME solve_product_vem_k1_cut_bimetal_warpage_rate
        COMMAND chipcae_test_product_vem_k1_cut_bimetal_warpage_rate)
    set_tests_properties(solve_product_vem_k1_cut_bimetal_warpage_rate PROPERTIES
        TIMEOUT 300 LABELS "solve;vem;numerical;module;owner:M3"
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")

    add_executable(chipcae_test_product_vem_copper
        ${PROJECT_SOURCE_DIR}/tests/solve/product/test_vem_copper.cpp)
    target_include_directories(chipcae_test_product_vem_copper PRIVATE
        ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src
        ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/include ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src
        ${PROJECT_SOURCE_DIR}/io/include ${PROJECT_SOURCE_DIR}/material/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(chipcae_test_product_vem_copper PRIVATE chipcae::fem chipcae::fvm)
    chipcae_set_warnings(chipcae_test_product_vem_copper)
    # Reuse the complete product fixtures with private restart diagnostics only in tests.
    foreach(_fixture vem_copper vem_k1_cut_bimetal_warpage_rate)
        set(_proof chipcae_test_restart_proof_${_fixture})
        add_executable(${_proof}
            ${PROJECT_SOURCE_DIR}/tests/solve/product/test_${_fixture}.cpp
            src/product_thermoelastic.cpp)
        target_compile_definitions(${_proof} PRIVATE CHIPCAE_FEM_TEST_HOOKS=1)
        get_target_property(_includes chipcae_test_product_vem_copper INCLUDE_DIRECTORIES)
        target_include_directories(${_proof} PRIVATE ${_includes})
        target_link_libraries(${_proof} PRIVATE chipcae::fem chipcae::fvm chipcae::adapt)
        if(OpenMP_CXX_FOUND)
            target_link_libraries(${_proof} PRIVATE OpenMP::OpenMP_CXX)
        endif()
        chipcae_set_warnings(${_proof})
        add_test(NAME solve_restart_proof_${_fixture} COMMAND ${_proof})
        set_tests_properties(solve_restart_proof_${_fixture} PROPERTIES
            TIMEOUT 600 LABELS "solve;vem;numerical;module;owner:M3"
            ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
    endforeach()
    # The exhausted-budget boundary reuses copper-44 with a test-only restart restriction.
    # Neither the product library nor the unrestricted proof targets use this adapter.
    add_executable(chipcae_test_vem_restart_boundary
        ${PROJECT_SOURCE_DIR}/tests/solve/product/test_vem_copper.cpp
        ${PROJECT_SOURCE_DIR}/tests/solve/product/restart_boundary_solver.cpp)
    target_compile_definitions(chipcae_test_vem_restart_boundary PRIVATE
        CHIPCAE_FEM_TEST_HOOKS=1 CHIPCAE_RESTART_BOUNDARY_TEST=1)
    target_include_directories(chipcae_test_vem_restart_boundary PRIVATE ${_includes})
    target_link_libraries(chipcae_test_vem_restart_boundary PRIVATE
        chipcae::fem chipcae::fvm chipcae::adapt)
    if(OpenMP_CXX_FOUND)
        target_link_libraries(chipcae_test_vem_restart_boundary PRIVATE OpenMP::OpenMP_CXX)
    endif()
    chipcae_set_warnings(chipcae_test_vem_restart_boundary)
    add_test(NAME solve_product_vem_copper COMMAND chipcae_test_product_vem_copper)
    set_tests_properties(solve_product_vem_copper PROPERTIES TIMEOUT 120 LABELS "solve;vem;numerical;tierA;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
endif()

if(CHIPCAE_ENABLE_MFEM AND MFEM_USE_PETSC AND CHIPCAE_BUILD_TESTS)
    add_executable(chipcae_test_product_closed_loop ${PROJECT_SOURCE_DIR}/tests/solve/product/test_closed_loop.cpp)
    target_include_directories(chipcae_test_product_closed_loop PRIVATE ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_product_closed_loop PRIVATE chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_closed_loop)
    add_test(NAME solve_product_closed_loop COMMAND chipcae_test_product_closed_loop)
    set_tests_properties(solve_product_closed_loop PROPERTIES TIMEOUT 180 LABELS "solve;numerical;tierA;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
    add_executable(chipcae_test_product_adapt_mms ${PROJECT_SOURCE_DIR}/tests/solve/product/test_adapt_mms.cpp)
    target_include_directories(chipcae_test_product_adapt_mms PRIVATE ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_product_adapt_mms PRIVATE chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_adapt_mms)
    add_test(NAME solve_product_adapt_mms COMMAND chipcae_test_product_adapt_mms)
    set_tests_properties(solve_product_adapt_mms PROPERTIES TIMEOUT 600 LABELS "solve;numerical;adapt;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
    add_executable(chipcae_test_product_adapt_mech3d ${PROJECT_SOURCE_DIR}/tests/solve/product/test_adapt_mech3d.cpp)
    target_include_directories(chipcae_test_product_adapt_mech3d PRIVATE ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(chipcae_test_product_adapt_mech3d PRIVATE chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_adapt_mech3d)
    add_test(NAME solve_product_adapt_mech3d COMMAND chipcae_test_product_adapt_mech3d)
    set_tests_properties(solve_product_adapt_mech3d PROPERTIES TIMEOUT 600 LABELS "solve;numerical;adapt;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
    add_executable(chipcae_test_product_adapt_thermal3d ${PROJECT_SOURCE_DIR}/tests/solve/product/test_adapt_thermal3d.cpp)
    target_include_directories(chipcae_test_product_adapt_thermal3d PRIVATE ${PROJECT_SOURCE_DIR}/solvers/fvm/tests ${PROJECT_SOURCE_DIR}/solvers/fvm/src)
    target_link_libraries(chipcae_test_product_adapt_thermal3d PRIVATE chipcae::fem chipcae::fvm chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_adapt_thermal3d)
    add_test(NAME solve_product_adapt_thermal3d COMMAND chipcae_test_product_adapt_thermal3d)
    set_tests_properties(solve_product_adapt_thermal3d PROPERTIES TIMEOUT 600 LABELS "solve;numerical;tierA;adapt;module;owner:M3" ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
endif()
