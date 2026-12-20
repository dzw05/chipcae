if(CHIPCAE_ENABLE_ECAD AND TARGET chipcae_geometry_ecad)
    chipcae_auto_tests(
        LIBS chipcae::geometry_ecad
        LABELS tierA
        TIMEOUT 60
        PREFIX import_
    )
    target_compile_definitions(
        chipcae_autotest_tests_unit_test_import_via_plating_closure_import_via_plating_closure
        PRIVATE CHIPCAE_ENABLE_ECAD=1
    )
    set_tests_properties(import_via_plating_closure PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endif()
