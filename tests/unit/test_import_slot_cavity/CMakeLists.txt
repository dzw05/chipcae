if(CHIPCAE_ENABLE_ECAD AND TARGET chipcae-import)
    chipcae_auto_tests(LIBS chipcae::geometry_ecad LABELS tierA TIMEOUT 60 PREFIX import_)
    set(_slot chipcae_autotest_tests_unit_test_import_slot_cavity_import_slot_cavity)
    target_compile_definitions(${_slot} PRIVATE CHIPCAE_ENABLE_ECAD=1)
    add_dependencies(${_slot} chipcae-import)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    foreach(_case file_thickness solid map_pair_key map_too_thick missing_plating
                  round_equivalence unsupported rotation_wrap kicad4l inch_drill mixed)
        add_test(NAME import_slot_cavity_${_case}
            COMMAND ${_slot} ${_case} ${Python3_EXECUTABLE} $<TARGET_FILE:chipcae-import>)
        set_tests_properties(import_slot_cavity_${_case} PROPERTIES LABELS tierA TIMEOUT 60)
    endforeach()
endif()
