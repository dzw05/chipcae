# SPDX-License-Identifier: Apache-2.0
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(_synth_script "${CMAKE_CURRENT_SOURCE_DIR}/test_synth_board_gen.py")
set(_synth_params "${CMAKE_CURRENT_SOURCE_DIR}/boards.json")
foreach(_case geometry params_table errors)
    add_test(NAME synth_board_gen_${_case}
        COMMAND "${Python3_EXECUTABLE}" "${_synth_script}" ${_case}
            --source "${PROJECT_SOURCE_DIR}" --params "${_synth_params}")
    set_tests_properties(synth_board_gen_${_case} PROPERTIES
        LABELS "integration;vv" TIMEOUT 120)
endforeach()
if(CHIPCAE_ENABLE_ECAD)
    if(NOT TARGET chipcae-import)
        message(FATAL_ERROR "synth board readback requires chipcae-import")
    endif()
    add_test(NAME synth_board_gen_import_readback
        COMMAND "${Python3_EXECUTABLE}" "${_synth_script}" import_readback
            --source "${PROJECT_SOURCE_DIR}" --params "${_synth_params}"
            --importer "$<TARGET_FILE:chipcae-import>"
            --material-map "${PROJECT_SOURCE_DIR}/tests/integration/f1130_uncut_cli/material_map.json")
    set_tests_properties(synth_board_gen_import_readback PROPERTIES
        LABELS "integration;vv" TIMEOUT 120)
endif()
