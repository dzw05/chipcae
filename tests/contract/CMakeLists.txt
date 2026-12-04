find_package(Python3 COMPONENTS Interpreter REQUIRED)
execute_process(COMMAND ${Python3_EXECUTABLE} -c "import numpy, h5py"
    RESULT_VARIABLE _contract_numpy_result ERROR_VARIABLE _contract_numpy_error)
if(NOT _contract_numpy_result EQUAL 0)
    message(FATAL_ERROR "FATAL_ERROR: Python numpy/h5py required for contract_output_desktop and "
        "contract_output_solver (when registered); install numpy h5py "
        "(python3-numpy python3-h5py). ${_contract_numpy_error}")
endif()
add_test(NAME contract_output_desktop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/test_outputs.py desktop ${PROJECT_SOURCE_DIR})
set_tests_properties(contract_output_desktop PROPERTIES LABELS "contract" TIMEOUT 600)
if(TARGET chipcae-solve)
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
    --mode contract --solver-target $<TARGET_EXISTS:chipcae-solve>)
set_tests_properties(contract_noskip_stage2_skip77 PROPERTIES
    TIMEOUT 60 LABELS "contract;configuration;unit;owner:M3")
