if(CHIPCAE_ENABLE_ECAD AND TARGET chipcae_geometry_ecad)
    chipcae_auto_tests(
        LIBS chipcae::geometry_ecad
        LABELS tierA
        TIMEOUT 60
        PREFIX import_
    )
    target_include_directories(
        chipcae_autotest_tests_unit_test_import_ipc_via_fraction_skip_import_ipc_via_fraction_skip
        PRIVATE ${PROJECT_SOURCE_DIR}/geometry/ecad/src
    )
    set_tests_properties(import_ipc_via_fraction_skip PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()
