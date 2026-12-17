if(CHIPCAE_ENABLE_ECAD AND TARGET chipcae-import)
    chipcae_auto_tests(LIBS chipcae::geometry_ecad chipcae_mesh_background LABELS tierA TIMEOUT 120 PREFIX import_)
    set(_api chipcae_autotest_tests_unit_test_import_via_annulus_import_via_annulus_api)
    target_include_directories(${_api} PRIVATE ${PROJECT_SOURCE_DIR}/geometry/ecad/src)
    add_dependencies(${_api} chipcae-import)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    foreach(_case file_thickness map_key_pair global_key map_key_pair_diameter
        map_thickness_ge_radius map_key_multi_match standard_key_rejected reject_reason_order
        priority no_default solid radius_sweep orientation n_template copper_base_onoff
        bytes_unchanged assembly_part_overlap mixed_metal copper_fraction_py)
        add_test(NAME import_via_annulus_${_case}
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/acceptance.py ${_case})
        set_tests_properties(import_via_annulus_${_case} PROPERTIES LABELS tierA TIMEOUT 180
            ENVIRONMENT "CHIPCAE_SOURCE_DIR=${PROJECT_SOURCE_DIR};CHIPCAE_BINARY_DIR=${PROJECT_BINARY_DIR};CHIPCAE_IMPORT_EXE=$<TARGET_FILE:chipcae-import>"
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    endforeach()
    # Assembly fixtures report unavailable optional OCCT support with exit 77.
    set_tests_properties(import_via_annulus_assembly_part_overlap PROPERTIES SKIP_RETURN_CODE 77)
    set_tests_properties(import_via_annulus_api PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()
