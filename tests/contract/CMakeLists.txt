find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME contract_output_desktop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/test_outputs.py desktop ${PROJECT_SOURCE_DIR})
set_tests_properties(contract_output_desktop PROPERTIES LABELS "contract" TIMEOUT 600)
if(TARGET chipcae_solve_backend)
    add_test(NAME contract_output_solver COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_outputs.py solver ${PROJECT_SOURCE_DIR} $<TARGET_FILE:chipcae-solve>)
    set_tests_properties(contract_output_solver PROPERTIES LABELS "contract" TIMEOUT 600)
endif()
if(CHIPCAE_ENABLE_ECAD AND CHIPCAE_ENABLE_JSONCONS)
    add_executable(chipcae_contract_ecad_stack ecad_stack.cpp)
    target_link_libraries(chipcae_contract_ecad_stack PRIVATE chipcae::geometry_ecad chipcae_stack chipcae_mesh_background)
    chipcae_set_warnings(chipcae_contract_ecad_stack)
    add_test(NAME contract_ecad_stack COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_ecad_stack.py ${PROJECT_SOURCE_DIR} $<TARGET_FILE:chipcae_contract_ecad_stack>)
    set_tests_properties(contract_ecad_stack PROPERTIES LABELS "contract" TIMEOUT 120)
endif()

execute_process(COMMAND ${Python3_EXECUTABLE} -c "import jsonschema, referencing"
    RESULT_VARIABLE _contract_schema_result ERROR_VARIABLE _contract_schema_error)
if(_contract_schema_result EQUAL 0)
    add_test(NAME contract_assembly_schema COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/validate_assembly.py ${PROJECT_SOURCE_DIR})
    set_tests_properties(contract_assembly_schema PROPERTIES LABELS "contract")
else()
    message(STATUS "contract_assembly_schema not registered: missing jsonschema/referencing; INFRA: add to .github/workflows/ci.yml:200")
endif()

if(CHIPCAE_ENABLE_JSONCONS)
    add_executable(chipcae_contract_stack_relpath stack_relpath.cpp)
    target_link_libraries(chipcae_contract_stack_relpath PRIVATE chipcae_stack)
    chipcae_set_warnings(chipcae_contract_stack_relpath)
    add_test(NAME contract_stack_relpath COMMAND chipcae_contract_stack_relpath ${PROJECT_SOURCE_DIR})
    set_tests_properties(contract_stack_relpath PROPERTIES LABELS "contract" TIMEOUT 60)
endif()

# Contract half of the acceptance runs once, independently of the solve checks.
add_test(NAME contract_noskip_stage2_skip77 COMMAND ${Python3_EXECUTABLE}
    ${PROJECT_SOURCE_DIR}/tests/solve/test_noskip_stage2_skip77.py
    ${PROJECT_SOURCE_DIR} ${PROJECT_BINARY_DIR} --config $<CONFIG>
    --mode contract --solver-target $<TARGET_EXISTS:chipcae_solve_backend>)
set_tests_properties(contract_noskip_stage2_skip77 PROPERTIES
    TIMEOUT 60 LABELS "contract;configuration;unit;owner:M3")

# I5 v0.3.3 P5: either side's owner retains the host-only shared-face record.
if(CHIPCAE_ENABLE_MFEM)
    add_executable(chipcae_contract_i5_psf_partition i5_psf_partition.cpp)
    target_link_libraries(chipcae_contract_i5_psf_partition PRIVATE chipcae_mesh_mfem)
    chipcae_set_warnings(chipcae_contract_i5_psf_partition)
    if(CHIPCAE_ENABLE_MPI)
        foreach(n 1 2 4)
            add_test(NAME contract_i5_psf_partition_${n}
                COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} ${n} ${MPIEXEC_PREFLAGS}
                    $<TARGET_FILE:chipcae_contract_i5_psf_partition> ${MPIEXEC_POSTFLAGS})
            set_tests_properties(contract_i5_psf_partition_${n} PROPERTIES
                LABELS "contract;mesh;mfem;mpi" PROCESSORS ${n} TIMEOUT 60)
        endforeach()
    else()
        add_test(NAME contract_i5_psf_partition COMMAND chipcae_contract_i5_psf_partition)
        set_tests_properties(contract_i5_psf_partition PROPERTIES
            LABELS "contract;mesh;mfem" TIMEOUT 60)
    endif()
endif()

# P6: psf is absent from device views and has no effect on stats or export.
add_executable(chipcae_contract_i5_psf_hostonly i5_psf_hostonly.cpp)
target_link_libraries(chipcae_contract_i5_psf_hostonly PRIVATE chipcae_mesh_cut)
chipcae_set_warnings(chipcae_contract_i5_psf_hostonly)
add_test(NAME contract_i5_psf_hostonly COMMAND chipcae_contract_i5_psf_hostonly)
set_tests_properties(contract_i5_psf_hostonly PROPERTIES LABELS "contract;mesh" TIMEOUT 60)
if(CHIPCAE_ENABLE_HDF5)
    target_link_libraries(chipcae_contract_i5_psf_hostonly PRIVATE chipcae_mesh_vtkhdf)
    target_include_directories(chipcae_contract_i5_psf_hostonly PRIVATE ${HDF5_INCLUDE_DIRS})
    target_compile_definitions(chipcae_contract_i5_psf_hostonly PRIVATE CHIPCAE_ENABLE_HDF5=1)
    set_tests_properties(contract_i5_psf_hostonly PROPERTIES RUN_SERIAL TRUE)
endif()

# Keep the serial test name available in MPI builds; _1 remains a compatible alias.
if(CHIPCAE_ENABLE_MFEM AND CHIPCAE_ENABLE_MPI)
    add_test(NAME contract_i5_psf_partition
        COMMAND ${MPIEXEC_EXECUTABLE} ${MPIEXEC_NUMPROC_FLAG} 1 ${MPIEXEC_PREFLAGS}
            $<TARGET_FILE:chipcae_contract_i5_psf_partition> ${MPIEXEC_POSTFLAGS})
    set_tests_properties(contract_i5_psf_partition PROPERTIES
        LABELS "contract;mesh;mfem;mpi" PROCESSORS 1 TIMEOUT 60)
endif()
