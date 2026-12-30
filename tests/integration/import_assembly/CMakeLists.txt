set(assembly_test_libs chipcae::geometry chipcae_mesh_cut)
# Register locally so JSON-only writer tests follow the production feature switch.
# Keep the target names and test defaults used by chipcae_auto_tests.
function(register_assembly_tests)
    file(GLOB assembly_cpp_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp")
    file(GLOB assembly_python_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/test_*.py")
    list(SORT assembly_cpp_tests)
    list(SORT assembly_python_tests)
    set(assembly_test_sources ${assembly_cpp_tests} ${assembly_python_tests})
    set(json_writer_tests stack_writer_empty_body stack_writer_outline_polyset stack_writer_roundtrip)
    foreach(source IN LISTS assembly_test_sources)
        get_filename_component(stem "${source}" NAME_WE)
        get_filename_component(extension "${source}" LAST_EXT)
        if(stem MATCHES "^test_occt_" AND NOT CHIPCAE_ENABLE_OCCT)
            continue()
        endif()
        string(REGEX REPLACE "^test_" "" name "${stem}")
        get_property(owner GLOBAL PROPERTY CHIPCAE_AUTOTEST_OWNER_${name})
        if(TEST ${name} OR owner)
            message(FATAL_ERROR "assembly test name '${name}' is already registered${owner}")
        endif()
        set_property(GLOBAL PROPERTY CHIPCAE_AUTOTEST_OWNER_${name} " by ${source}")
        set_property(GLOBAL PROPERTY CHIPCAE_TEST_SOURCE_${name} "${source}")
        if(extension STREQUAL ".cpp")
            set(exe "chipcae_autotest_tests_integration_import_assembly_${name}")
            add_executable(${exe} "${source}")
            target_link_libraries(${exe} PRIVATE ${assembly_test_libs})
            target_compile_definitions(${exe} PRIVATE CHIPCAE_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
                                                     CHIPCAE_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
            chipcae_set_warnings(${exe})
            if(name IN_LIST json_writer_tests AND NOT CHIPCAE_ENABLE_JSONCONS)
                continue()
            endif()
            add_test(NAME ${name} COMMAND ${exe})
        else()
            if(NOT Python3_EXECUTABLE)
                find_package(Python3 COMPONENTS Interpreter REQUIRED)
            endif()
            add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE} "${source}" "${PROJECT_SOURCE_DIR}")
            set_tests_properties(${name} PROPERTIES WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
                                                   SKIP_RETURN_CODE 77)
        endif()
        set(test_labels tierA)
        if(stem MATCHES "^test_occt_")
            list(APPEND test_labels occt)
        endif()
        set_tests_properties(${name} PROPERTIES TIMEOUT 60 LABELS "${test_labels}"
            ENVIRONMENT "CHIPCAE_SOURCE_DIR=${PROJECT_SOURCE_DIR};CHIPCAE_BINARY_DIR=${PROJECT_BINARY_DIR}")
    endforeach()
endfunction()
register_assembly_tests()
if(CHIPCAE_ENABLE_JSONCONS)
    set_tests_properties(stack_writer_outline_polyset PROPERTIES TIMEOUT 240)
else()
    set_tests_properties(import_assembly_error_mapping PROPERTIES SKIP_RETURN_CODE 77)
endif()

# Match the production writer's configured JSON support in its test translation units.
if(CHIPCAE_ENABLE_JSONCONS)
    foreach(test assembly_parts_summary stack_writer_empty_body stack_writer_outline_polyset stack_writer_roundtrip step_defect_mapping import_assembly_error_mapping assembly_placement_policy)
        target_compile_definitions(chipcae_autotest_tests_integration_import_assembly_${test}
            PRIVATE CHIPCAE_ENABLE_JSONCONS=1)
        target_link_libraries(chipcae_autotest_tests_integration_import_assembly_${test}
            PRIVATE jsoncons)
    endforeach()
endif()

if(CHIPCAE_ENABLE_JSONCONS AND CHIPCAE_ENABLE_ECAD)
    set(confirmation_test chipcae_autotest_tests_integration_import_assembly_assembly_confirmation_cli)
    target_compile_definitions(${confirmation_test} PRIVATE
        CHIPCAE_ASSEMBLY_CLI=1 CHIPCAE_ENABLE_JSONCONS=1 CHIPCAE_ENABLE_ECAD=1)
    target_link_libraries(${confirmation_test} PRIVATE chipcae::geometry_ecad chipcae_stack jsoncons)
    # import_assembly.cpp is compiled into this test and calls the shared orientation decision.
    target_sources(${confirmation_test} PRIVATE ${PROJECT_SOURCE_DIR}/kernel/src/ipc_orientation.cpp)
else()
    # Temporary skip: needs CHIPCAE_ENABLE_ECAD+CHIPCAE_ENABLE_JSONCONS.
    # Follow-up infra-ci-ecad-jsoncons must land before SP7b.
    set_tests_properties(assembly_confirmation_cli PROPERTIES SKIP_RETURN_CODE 77)
endif()

# assembly_top_orientation drives kernel/chipcae-import --assembly on IPC-2581 boards; that
# CLI path rejects (exit 7) unless ECAD and JSONCONS are both on. Skip (77) otherwise.
set(orientation_test chipcae_autotest_tests_integration_import_assembly_assembly_top_orientation)
if(CHIPCAE_ENABLE_JSONCONS AND CHIPCAE_ENABLE_ECAD)
    target_compile_definitions(${orientation_test} PRIVATE
        CHIPCAE_ENABLE_JSONCONS=1 CHIPCAE_ENABLE_ECAD=1)
endif()
set_tests_properties(assembly_top_orientation PROPERTIES SKIP_RETURN_CODE 77)
