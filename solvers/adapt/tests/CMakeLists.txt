foreach(_adapt_case IN ITEMS marking contracts background manufactured)
    add_executable(chipcae_test_adapt_${_adapt_case} test_${_adapt_case}.cpp)
    target_link_libraries(chipcae_test_adapt_${_adapt_case} PRIVATE chipcae::adapt)
    chipcae_set_warnings(chipcae_test_adapt_${_adapt_case})
    add_test(NAME adapt_${_adapt_case} COMMAND chipcae_test_adapt_${_adapt_case})
    set_tests_properties(adapt_${_adapt_case} PROPERTIES
        LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)
endforeach()

# Fixed meshes isolate k=1 bending, corner and cut-orientation errors.
add_executable(chipcae_diag_cutcell_locking diag_cutcell_locking.cpp)
target_link_libraries(chipcae_diag_cutcell_locking PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_diag_cutcell_locking)
foreach(_study IN ITEMS base z1 z2 xy1 corners rotation0 merge)
    add_custom_target(chipcae_cutcell_locking_${_study}
        COMMAND chipcae_diag_cutcell_locking ${_study}
        DEPENDS chipcae_diag_cutcell_locking USES_TERMINAL VERBATIM)
endforeach()
foreach(_layers IN ITEMS 1 2 4 8 16)
    add_custom_target(chipcae_cutcell_locking_strip${_layers}
        COMMAND chipcae_diag_cutcell_locking strip ${_layers}
        DEPENDS chipcae_diag_cutcell_locking USES_TERMINAL VERBATIM)
endforeach()

# Keep target-only build + verification in one queued build slot. The task shim
# propagates its held slot to nested commands; CTest remains serial.
add_custom_target(chipcae_adapt_check
    COMMAND ctest -R "^adapt_" -j1 --output-on-failure -V
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    DEPENDS chipcae_test_adapt_marking chipcae_test_adapt_contracts
            chipcae_test_adapt_background chipcae_test_adapt_manufactured
    USES_TERMINAL)

if(TARGET chipcae_mesh_cut)
    add_executable(chipcae_test_product_recut ${CMAKE_CURRENT_SOURCE_DIR}/../../../tests/solve/product/test_m2_recut.cpp)
    target_link_libraries(chipcae_test_product_recut PRIVATE chipcae::adapt)
    chipcae_set_warnings(chipcae_test_product_recut)
    add_test(NAME solve_product_m2_recut COMMAND chipcae_test_product_recut)
    set_tests_properties(solve_product_m2_recut PROPERTIES TIMEOUT 120 LABELS "solve;numerical;adapt;tierA;module;owner:M3")
endif()

add_executable(chipcae_test_adapt_cutcell_mesh test_cutcell_mesh.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_mesh PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_mesh)
add_test(NAME adapt_cutcell_mesh COMMAND chipcae_test_adapt_cutcell_mesh)
set_tests_properties(adapt_cutcell_mesh PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_patch test_cutcell_patch.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_patch PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_patch)
add_test(NAME adapt_cutcell_patch COMMAND chipcae_test_adapt_cutcell_patch)
set_tests_properties(adapt_cutcell_patch PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_mms test_cutcell_mms.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_mms PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_mms)
add_test(NAME adapt_cutcell_mms COMMAND chipcae_test_adapt_cutcell_mms)
set_tests_properties(adapt_cutcell_mms PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_custom_target(chipcae_cutcell_check
    COMMAND ctest -R "^(adapt_cutcell_|solve_product_cutcell_)" -j1 --output-on-failure -V
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    DEPENDS chipcae_test_adapt_cutcell_mesh chipcae_test_adapt_cutcell_patch chipcae_test_adapt_cutcell_mms
    USES_TERMINAL VERBATIM)

add_executable(chipcae_test_product_cutcell_bimetal test_product_cutcell_bimetal.cpp)
target_link_libraries(chipcae_test_product_cutcell_bimetal PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_product_cutcell_bimetal)
add_test(NAME solve_product_cutcell_bimetal COMMAND chipcae_test_product_cutcell_bimetal)
set_tests_properties(solve_product_cutcell_bimetal PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 600)
add_dependencies(chipcae_cutcell_check chipcae_test_product_cutcell_bimetal)

add_dependencies(chipcae_adapt_check chipcae_test_adapt_cutcell_mesh
    chipcae_test_adapt_cutcell_patch chipcae_test_adapt_cutcell_mms)

add_executable(chipcae_test_adapt_cutcell_traction test_cutcell_traction.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_traction PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_traction)
add_test(NAME adapt_cutcell_traction COMMAND chipcae_test_adapt_cutcell_traction)
set_tests_properties(adapt_cutcell_traction PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

# Long resource-bounded diagnostic, deliberately outside the CTest gate.
add_executable(chipcae_diag_cutcell_package diag_cutcell_package.cpp)
target_link_libraries(chipcae_diag_cutcell_package PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_diag_cutcell_package)
add_custom_target(chipcae_cutcell_package_diagnostic
    COMMAND chipcae_diag_cutcell_package
    DEPENDS chipcae_diag_cutcell_package USES_TERMINAL VERBATIM)

add_executable(chipcae_test_adapt_cutcell_sparse test_cutcell_sparse.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_sparse PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_sparse)
add_test(NAME adapt_cutcell_sparse COMMAND chipcae_test_adapt_cutcell_sparse)
set_tests_properties(adapt_cutcell_sparse PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_enriched test_cutcell_enriched.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_enriched PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_enriched)
add_test(NAME adapt_cutcell_enriched COMMAND chipcae_test_adapt_cutcell_enriched)
set_tests_properties(adapt_cutcell_enriched PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_diag_cutcell_dwr diag_cutcell_dwr.cpp)
target_link_libraries(chipcae_diag_cutcell_dwr PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_diag_cutcell_dwr)
add_custom_target(chipcae_cutcell_dwr_diagnostic
    COMMAND chipcae_diag_cutcell_dwr
    DEPENDS chipcae_diag_cutcell_dwr USES_TERMINAL VERBATIM)

# Independent, short r4 studies; diagnostics never replace the registered product gate.
add_executable(chipcae_diag_cutcell_warpage diag_cutcell_warpage.cpp)
target_link_libraries(chipcae_diag_cutcell_warpage PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_diag_cutcell_warpage)
foreach(_level RANGE 0 3)
    add_custom_target(chipcae_cutcell_warp_uniform${_level}
        COMMAND chipcae_diag_cutcell_warpage uniform ${_level}
        DEPENDS chipcae_diag_cutcell_warpage USES_TERMINAL VERBATIM)
endforeach()
add_custom_target(chipcae_cutcell_warp_merge
    COMMAND chipcae_diag_cutcell_warpage merge 2
    DEPENDS chipcae_diag_cutcell_warpage USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_warp_adaptive
    COMMAND chipcae_diag_cutcell_warpage adaptive 20
    DEPENDS chipcae_diag_cutcell_warpage USES_TERMINAL VERBATIM)

foreach(_goal_case IN ITEMS warpage goal_marking)
    add_executable(chipcae_test_adapt_cutcell_${_goal_case} test_cutcell_${_goal_case}.cpp)
    target_link_libraries(chipcae_test_adapt_cutcell_${_goal_case} PRIVATE chipcae::adapt)
    chipcae_set_warnings(chipcae_test_adapt_cutcell_${_goal_case})
    add_test(NAME adapt_cutcell_${_goal_case} COMMAND chipcae_test_adapt_cutcell_${_goal_case})
    set_tests_properties(adapt_cutcell_${_goal_case} PROPERTIES
        LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)
endforeach()

foreach(_nx IN ITEMS 16 32)
    foreach(_layers IN ITEMS 1 2 4 8)
        add_custom_target(chipcae_cutcell_locking_strip_nx${_nx}_z${_layers}
            COMMAND chipcae_diag_cutcell_locking strip ${_layers} ${_nx}
            DEPENDS chipcae_diag_cutcell_locking USES_TERMINAL VERBATIM)
    endforeach()
endforeach()

add_executable(chipcae_test_adapt_cutcell_vem2_patch test_cutcell_vem2_patch.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_vem2_patch PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_vem2_patch)
add_test(NAME adapt_cutcell_vem2_patch COMMAND chipcae_test_adapt_cutcell_vem2_patch)
set_tests_properties(adapt_cutcell_vem2_patch PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_vem2_mms test_cutcell_vem2_mms.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_vem2_mms PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_vem2_mms)
add_test(NAME adapt_cutcell_vem2_mms COMMAND chipcae_test_adapt_cutcell_vem2_mms)
set_tests_properties(adapt_cutcell_vem2_mms PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_vem2_mechanics test_cutcell_vem2_mechanics.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_vem2_mechanics PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_vem2_mechanics)
add_test(NAME adapt_cutcell_vem2_mechanics COMMAND chipcae_test_adapt_cutcell_vem2_mechanics)
set_tests_properties(adapt_cutcell_vem2_mechanics PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_vem2_elastic_mms test_cutcell_vem2_elastic_mms.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_vem2_elastic_mms PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_vem2_elastic_mms)
add_test(NAME adapt_cutcell_vem2_elastic_mms COMMAND chipcae_test_adapt_cutcell_vem2_elastic_mms)
set_tests_properties(adapt_cutcell_vem2_elastic_mms PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

foreach(_layers IN ITEMS 1 2 4 8)
    add_custom_target(chipcae_cutcell_locking_k2_strip${_layers}
        COMMAND chipcae_diag_cutcell_locking strip2 ${_layers} 16
        DEPENDS chipcae_diag_cutcell_locking USES_TERMINAL VERBATIM)
endforeach()

add_executable(chipcae_test_adapt_cutcell_vem2_material_patch test_cutcell_vem2_material_patch.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_vem2_material_patch PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_vem2_material_patch)
add_test(NAME adapt_cutcell_vem2_material_patch COMMAND chipcae_test_adapt_cutcell_vem2_material_patch)
set_tests_properties(adapt_cutcell_vem2_material_patch PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_direct test_cutcell_direct.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_direct PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_direct)
add_test(NAME adapt_cutcell_direct COMMAND chipcae_test_adapt_cutcell_direct)
set_tests_properties(adapt_cutcell_direct PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_custom_target(chipcae_cutcell_direct_strip_check
    COMMAND chipcae_diag_cutcell_locking strip2 2 16
    DEPENDS chipcae_diag_cutcell_locking USES_TERMINAL VERBATIM)

add_executable(chipcae_test_adapt_cutcell_quadratic_state test_cutcell_quadratic_state.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_quadratic_state PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_quadratic_state)
add_test(NAME adapt_cutcell_quadratic_state COMMAND chipcae_test_adapt_cutcell_quadratic_state)
set_tests_properties(adapt_cutcell_quadratic_state PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_celik test_cutcell_celik.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_celik PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_celik)
add_test(NAME adapt_cutcell_celik COMMAND chipcae_test_adapt_cutcell_celik)
set_tests_properties(adapt_cutcell_celik PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

foreach(_nx IN ITEMS 16 32 64)
    foreach(_layers IN ITEMS 1 2 4)
        add_custom_target(chipcae_cutcell_k2_strip_nx${_nx}_z${_layers}
            COMMAND chipcae_diag_cutcell_locking strip2 ${_layers} ${_nx}
            DEPENDS chipcae_diag_cutcell_locking USES_TERMINAL VERBATIM)
    endforeach()
endforeach()

add_executable(chipcae_diag_cutcell_temperature diag_cutcell_temperature.cpp)
target_link_libraries(chipcae_diag_cutcell_temperature PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_diag_cutcell_temperature)
foreach(_mode IN ITEMS uniform adaptive)
    add_custom_target(chipcae_cutcell_temperature_${_mode}
        COMMAND chipcae_diag_cutcell_temperature ${_mode}
        DEPENDS chipcae_diag_cutcell_temperature USES_TERMINAL VERBATIM)
endforeach()

add_executable(chipcae_diag_cutcell_rotation diag_cutcell_rotation.cpp)
target_link_libraries(chipcae_diag_cutcell_rotation PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_diag_cutcell_rotation)
foreach(_level IN ITEMS 2 3)
    foreach(_angle IN ITEMS 0 17)
        add_custom_target(chipcae_cutcell_k2_rotation_L${_level}_a${_angle}
            COMMAND chipcae_diag_cutcell_rotation ${_level} ${_angle}
            DEPENDS chipcae_diag_cutcell_rotation USES_TERMINAL VERBATIM)
    endforeach()
endforeach()

add_executable(chipcae_test_adapt_cutcell_amg test_cutcell_amg.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_amg PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_amg)
add_test(NAME adapt_cutcell_amg COMMAND chipcae_test_adapt_cutcell_amg)
set_tests_properties(adapt_cutcell_amg PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_package_amg test_cutcell_package_amg.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_package_amg PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_package_amg)
add_test(NAME adapt_cutcell_package_amg COMMAND chipcae_test_adapt_cutcell_package_amg)
set_tests_properties(adapt_cutcell_package_amg PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_diag_cutcell_k2_uniform diag_cutcell_k2_uniform.cpp)
target_link_libraries(chipcae_diag_cutcell_k2_uniform PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_diag_cutcell_k2_uniform)
foreach(_level RANGE 0 3)
    add_custom_target(chipcae_cutcell_k2_uniform_L${_level}
        COMMAND chipcae_diag_cutcell_k2_uniform ${_level} 0
        DEPENDS chipcae_diag_cutcell_k2_uniform USES_TERMINAL VERBATIM)
endforeach()
add_custom_target(chipcae_cutcell_k2_uniform_warm_L1
    COMMAND chipcae_diag_cutcell_k2_uniform 1 1
    DEPENDS chipcae_diag_cutcell_k2_uniform USES_TERMINAL VERBATIM)

add_custom_target(chipcae_cutcell_k2_uniform_size_L3
    COMMAND chipcae_diag_cutcell_k2_uniform 3 size
    DEPENDS chipcae_diag_cutcell_k2_uniform USES_TERMINAL VERBATIM)

foreach(_angle IN ITEMS 0 17)
    add_custom_target(chipcae_cutcell_k2_rotation_geometry_L3_a${_angle}
        COMMAND chipcae_diag_cutcell_rotation 3 ${_angle} geometry
        DEPENDS chipcae_diag_cutcell_rotation USES_TERMINAL VERBATIM)
endforeach()

add_executable(chipcae_test_adapt_cutcell_amg_rbm test_cutcell_amg_rbm.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_amg_rbm PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_amg_rbm)
add_test(NAME adapt_cutcell_amg_rbm COMMAND chipcae_test_adapt_cutcell_amg_rbm)
set_tests_properties(adapt_cutcell_amg_rbm PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_thermal test_cutcell_thermal.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_thermal PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_thermal)
foreach(_case IN ITEMS patch purity)
    add_test(NAME adapt_cutcell_thermal_${_case} COMMAND chipcae_test_adapt_cutcell_thermal ${_case})
    set_tests_properties(adapt_cutcell_thermal_${_case} PROPERTIES
        LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)
endforeach()

add_executable(chipcae_test_adapt_cutcell_thermal_mms test_cutcell_thermal_mms.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_thermal_mms PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_thermal_mms)
add_test(NAME adapt_cutcell_thermal_mms COMMAND chipcae_test_adapt_cutcell_thermal_mms)
set_tests_properties(adapt_cutcell_thermal_mms PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

foreach(_level RANGE 0 2)
    foreach(_mode IN ITEMS heat constant centroid fineheat linear linear-centroid)
        add_custom_target(chipcae_cutcell_r6d_${_mode}_L${_level}
            COMMAND chipcae_diag_cutcell_k2_uniform ${_level} 0 ${_mode}
            DEPENDS chipcae_diag_cutcell_k2_uniform USES_TERMINAL VERBATIM)
    endforeach()
endforeach()

add_executable(chipcae_test_adapt_cutcell_package_p2_qoi test_cutcell_package_p2_qoi.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_package_p2_qoi PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_package_p2_qoi)
add_test(NAME adapt_cutcell_package_p2_qoi COMMAND chipcae_test_adapt_cutcell_package_p2_qoi)
set_tests_properties(adapt_cutcell_package_p2_qoi PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_pmultigrid test_cutcell_pmultigrid.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_pmultigrid PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_test_adapt_cutcell_pmultigrid)
add_test(NAME adapt_cutcell_pmultigrid COMMAND chipcae_test_adapt_cutcell_pmultigrid)
set_tests_properties(adapt_cutcell_pmultigrid PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

foreach(_level RANGE 0 4)
    add_custom_target(chipcae_cutcell_r6d_replay_constant_L${_level}
        COMMAND cmake -E env CHIPCAE_CUTCELL_REQUIRE_REPLAY=1
            $<TARGET_FILE:chipcae_diag_cutcell_k2_uniform> ${_level} 0 constant
        DEPENDS chipcae_diag_cutcell_k2_uniform USES_TERMINAL VERBATIM)
endforeach()

add_executable(chipcae_diag_cutcell_strip_end diag_cutcell_strip_end.cpp)
target_link_libraries(chipcae_diag_cutcell_strip_end PRIVATE chipcae::adapt)
chipcae_set_warnings(chipcae_diag_cutcell_strip_end)
foreach(_nx IN ITEMS 16 32 64)
    foreach(_end IN ITEMS 0 1)
        add_custom_target(chipcae_cutcell_r6d_strip_end_nx${_nx}_${_end}
            COMMAND chipcae_diag_cutcell_strip_end ${_nx} ${_end}
            DEPENDS chipcae_diag_cutcell_strip_end USES_TERMINAL VERBATIM)
    endforeach()
endforeach()

add_executable(chipcae_test_adapt_cutcell_coupled_dual test_cutcell_coupled_dual.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_coupled_dual PRIVATE chipcae::adapt)
target_include_directories(chipcae_test_adapt_cutcell_coupled_dual PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_test_adapt_cutcell_coupled_dual)
add_test(NAME adapt_cutcell_coupled_dual COMMAND chipcae_test_adapt_cutcell_coupled_dual)
set_tests_properties(adapt_cutcell_coupled_dual PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_vem2_conditioning test_cutcell_vem2_conditioning.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_vem2_conditioning PRIVATE chipcae::adapt)
target_include_directories(chipcae_test_adapt_cutcell_vem2_conditioning PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_test_adapt_cutcell_vem2_conditioning)
add_test(NAME adapt_cutcell_vem2_conditioning COMMAND chipcae_test_adapt_cutcell_vem2_conditioning)
set_tests_properties(adapt_cutcell_vem2_conditioning PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_adapt_cutcell_matrix_free test_cutcell_matrix_free.cpp)
target_link_libraries(chipcae_test_adapt_cutcell_matrix_free PRIVATE chipcae::adapt)
target_include_directories(chipcae_test_adapt_cutcell_matrix_free PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_test_adapt_cutcell_matrix_free)
add_test(NAME adapt_cutcell_matrix_free COMMAND chipcae_test_adapt_cutcell_matrix_free)
set_tests_properties(adapt_cutcell_matrix_free PROPERTIES LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_test_cutcell_heat_package_mms test_cutcell_heat_package_mms.cpp)
target_link_libraries(chipcae_test_cutcell_heat_package_mms PRIVATE chipcae::adapt)
target_include_directories(chipcae_test_cutcell_heat_package_mms PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_test_cutcell_heat_package_mms)
add_test(NAME adapt_cutcell_heat_package_mms COMMAND chipcae_test_cutcell_heat_package_mms)
set_tests_properties(adapt_cutcell_heat_package_mms PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)

add_executable(chipcae_diag_cutcell_heat_package diag_cutcell_heat_package.cpp)
target_link_libraries(chipcae_diag_cutcell_heat_package PRIVATE chipcae::adapt)
target_include_directories(chipcae_diag_cutcell_heat_package PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_diag_cutcell_heat_package)
add_custom_target(chipcae_cutcell_heat_package_uniform
    COMMAND chipcae_diag_cutcell_heat_package
    DEPENDS chipcae_diag_cutcell_heat_package USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_heat_package_adaptive
    COMMAND cmake -E env CHIPCAE_CUTCELL_HEAT_PATH=HEAT $<TARGET_FILE:chipcae_diag_cutcell_heat_package>
    DEPENDS chipcae_diag_cutcell_heat_package USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_heat_package_coupled
    COMMAND cmake -E env CHIPCAE_CUTCELL_HEAT_PATH=COUPLED $<TARGET_FILE:chipcae_diag_cutcell_heat_package>
    DEPENDS chipcae_diag_cutcell_heat_package USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_heat_package_mms_L3
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_LEVEL=3 $<TARGET_FILE:chipcae_test_cutcell_heat_package_mms>
    DEPENDS chipcae_test_cutcell_heat_package_mms USES_TERMINAL VERBATIM)

add_custom_target(chipcae_cutcell_heat_package_verify
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_LEVEL=3 $<TARGET_FILE:chipcae_test_cutcell_heat_package_mms>
    COMMAND cmake -E env CHIPCAE_CUTCELL_HEAT_PATH=heat $<TARGET_FILE:chipcae_diag_cutcell_heat_package>
    COMMAND ctest --test-dir ${CMAKE_BINARY_DIR} -R cutcell -E solve_product_cutcell_bimetal --output-on-failure -j1
    DEPENDS chipcae_test_cutcell_heat_package_mms chipcae_diag_cutcell_heat_package
    USES_TERMINAL VERBATIM)

add_executable(chipcae_test_cutcell_k2_package_mms test_cutcell_k2_package_mms.cpp)
target_link_libraries(chipcae_test_cutcell_k2_package_mms PRIVATE chipcae::adapt)
target_include_directories(chipcae_test_cutcell_k2_package_mms PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_test_cutcell_k2_package_mms)
add_test(NAME adapt_cutcell_k2_package_mms COMMAND cmake -E env
    --unset=CHIPCAE_CUTCELL_MMS_PROJECTION_ONLY --unset=CHIPCAE_CUTCELL_MMS_GEOMETRY_ONLY
    CHIPCAE_CUTCELL_MMS_CONTROL=REGISTERED CHIPCAE_CUTCELL_MMS_OPERATOR=ASSEMBLED
    CHIPCAE_CUTCELL_MMS_LEVEL=2 $<TARGET_FILE:chipcae_test_cutcell_k2_package_mms>)
set_tests_properties(adapt_cutcell_k2_package_mms PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)
add_custom_target(chipcae_cutcell_k2_package_mms_verify
    COMMAND ctest --test-dir ${CMAKE_BINARY_DIR} -R ^adapt_cutcell_k2_package_mms$ --output-on-failure -V -j1
    DEPENDS chipcae_test_cutcell_k2_package_mms USES_TERMINAL VERBATIM)

add_executable(chipcae_diag_cutcell_mech_package diag_cutcell_mech_package.cpp)
target_link_libraries(chipcae_diag_cutcell_mech_package PRIVATE chipcae::adapt)
target_include_directories(chipcae_diag_cutcell_mech_package PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_diag_cutcell_mech_package)
add_custom_target(chipcae_cutcell_mech_package_uniform
    COMMAND chipcae_diag_cutcell_mech_package
    DEPENDS chipcae_diag_cutcell_mech_package USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_mech_package_adaptive
    COMMAND cmake -E env CHIPCAE_CUTCELL_MECH_PATH=ADAPTIVE $<TARGET_FILE:chipcae_diag_cutcell_mech_package>
    DEPENDS chipcae_diag_cutcell_mech_package USES_TERMINAL VERBATIM)

add_custom_target(chipcae_cutcell_k2_package_regression
    COMMAND ctest --test-dir ${CMAKE_BINARY_DIR} -R cutcell -E solve_product_cutcell_bimetal --output-on-failure -V -j1
    DEPENDS chipcae_test_cutcell_k2_package_mms chipcae_diag_cutcell_mech_package
    USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_k2_package_mms_L3
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_LEVEL=3 $<TARGET_FILE:chipcae_test_cutcell_k2_package_mms>
    DEPENDS chipcae_test_cutcell_k2_package_mms USES_TERMINAL VERBATIM)

add_custom_target(chipcae_cutcell_k2_package_mms_control
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_CONTROL=HOMOGENEOUS CHIPCAE_CUTCELL_MMS_OPERATOR=ASSEMBLED CHIPCAE_CUTCELL_MMS_LEVEL=2 $<TARGET_FILE:chipcae_test_cutcell_k2_package_mms>
    DEPENDS chipcae_test_cutcell_k2_package_mms USES_TERMINAL VERBATIM)

add_custom_target(chipcae_cutcell_k2_package_mms_packed
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_CONTROL=REGISTERED CHIPCAE_CUTCELL_MMS_OPERATOR=CELLPACKED CHIPCAE_CUTCELL_MMS_LEVEL=2 $<TARGET_FILE:chipcae_test_cutcell_k2_package_mms>
    DEPENDS chipcae_test_cutcell_k2_package_mms USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_k2_package_mms_packed_L3
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_CONTROL=REGISTERED CHIPCAE_CUTCELL_MMS_OPERATOR=CELLPACKED CHIPCAE_CUTCELL_MMS_LEVEL=3 CHIPCAE_CUTCELL_AMG_TRACE=1 $<TARGET_FILE:chipcae_test_cutcell_k2_package_mms>
    DEPENDS chipcae_test_cutcell_k2_package_mms USES_TERMINAL VERBATIM)

# Rebuild every statically linked verifier before running a current-library regression.
get_property(_cutcell_verification_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
set(_cutcell_verification_executables)
foreach(_target IN LISTS _cutcell_verification_targets)
    get_target_property(_target_type ${_target} TYPE)
    if(_target_type STREQUAL "EXECUTABLE")
        list(APPEND _cutcell_verification_executables ${_target})
    endif()
endforeach()
add_custom_target(chipcae_cutcell_current_old_regression
    COMMAND ctest --test-dir ${CMAKE_BINARY_DIR} -R cutcell -E "solve_product_cutcell_bimetal|adapt_cutcell_k2_package_mms" --output-on-failure -j1
    DEPENDS ${_cutcell_verification_executables} USES_TERMINAL VERBATIM)

add_custom_target(chipcae_cutcell_k2_package_projection_probe
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_PROJECTION_ONLY=1 CHIPCAE_CUTCELL_MMS_LEVEL=3 $<TARGET_FILE:chipcae_test_cutcell_k2_package_mms>
    DEPENDS chipcae_test_cutcell_k2_package_mms USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_k2_package_geometry_probe
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_PROJECTION_ONLY=1 CHIPCAE_CUTCELL_MMS_GEOMETRY_ONLY=1 CHIPCAE_CUTCELL_MMS_LEVEL=3 $<TARGET_FILE:chipcae_test_cutcell_k2_package_mms>
    DEPENDS chipcae_test_cutcell_k2_package_mms USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_heat_after_merge
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_LEVEL=3 $<TARGET_FILE:chipcae_test_cutcell_heat_package_mms>
    COMMAND cmake -E env CHIPCAE_CUTCELL_HEAT_PATH=UNIFORM $<TARGET_FILE:chipcae_diag_cutcell_heat_package>
    COMMAND cmake -E env CHIPCAE_CUTCELL_HEAT_PATH=HEAT $<TARGET_FILE:chipcae_diag_cutcell_heat_package>
    COMMAND cmake -E env CHIPCAE_CUTCELL_HEAT_PATH=COUPLED $<TARGET_FILE:chipcae_diag_cutcell_heat_package>
    DEPENDS chipcae_test_cutcell_heat_package_mms chipcae_diag_cutcell_heat_package
    USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_k2_package_mms_env_isolation
    COMMAND cmake -E env CHIPCAE_CUTCELL_MMS_PROJECTION_ONLY=1 CHIPCAE_CUTCELL_MMS_GEOMETRY_ONLY=1
        ctest --test-dir ${CMAKE_BINARY_DIR} -R ^adapt_cutcell_k2_package_mms$ --output-on-failure -V -j1
    DEPENDS chipcae_test_cutcell_k2_package_mms USES_TERMINAL VERBATIM)

add_executable(chipcae_diag_cutcell_coupled_compare diag_cutcell_coupled_compare.cpp diag_cutcell_package.cpp)
target_compile_definitions(chipcae_diag_cutcell_coupled_compare PRIVATE CHIPCAE_CUTCELL_PACKAGE_TRANSFER_ONLY=1)
target_link_libraries(chipcae_diag_cutcell_coupled_compare PRIVATE chipcae::adapt)
target_include_directories(chipcae_diag_cutcell_coupled_compare PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_diag_cutcell_coupled_compare)
add_custom_target(chipcae_cutcell_coupled_probe
    COMMAND cmake -E env CHIPCAE_CUTCELL_COUPLED_PATH=PROBES $<TARGET_FILE:chipcae_diag_cutcell_coupled_compare>
    DEPENDS chipcae_diag_cutcell_coupled_compare USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_coupled_uniform
    COMMAND cmake -E env CHIPCAE_CUTCELL_COUPLED_PATH=UNIFORM $<TARGET_FILE:chipcae_diag_cutcell_coupled_compare>
    DEPENDS chipcae_diag_cutcell_coupled_compare USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_coupled_adaptive
    COMMAND cmake -E env CHIPCAE_CUTCELL_COUPLED_PATH=ADAPTIVE $<TARGET_FILE:chipcae_diag_cutcell_coupled_compare>
    DEPENDS chipcae_diag_cutcell_coupled_compare USES_TERMINAL VERBATIM)
add_test(NAME adapt_cutcell_coupled_package_consistency COMMAND cmake -E env
    CHIPCAE_CUTCELL_COUPLED_PATH=PROBES $<TARGET_FILE:chipcae_diag_cutcell_coupled_compare>)
set_tests_properties(adapt_cutcell_coupled_package_consistency PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)
add_custom_target(chipcae_cutcell_current_all_regression
    COMMAND ctest --test-dir ${CMAKE_BINARY_DIR} -R cutcell -E solve_product_cutcell_bimetal --output-on-failure -j1
    DEPENDS ${_cutcell_verification_executables} chipcae_diag_cutcell_coupled_compare
    USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_heat_coverage_control
    COMMAND cmake -E env CHIPCAE_CUTCELL_COUPLED_PATH=HEAT_CONTROL $<TARGET_FILE:chipcae_diag_cutcell_coupled_compare>
    DEPENDS chipcae_diag_cutcell_coupled_compare USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_heat_coverage_extended
    COMMAND cmake -E env CHIPCAE_CUTCELL_COUPLED_PATH=HEAT_CONTROL CHIPCAE_CUTCELL_COVERAGE_LEVELS=12 $<TARGET_FILE:chipcae_diag_cutcell_coupled_compare>
    COMMAND ctest --test-dir ${CMAKE_BINARY_DIR} -R ^adapt_cutcell_coupled_package_consistency$ --output-on-failure -j1
    DEPENDS chipcae_diag_cutcell_coupled_compare USES_TERMINAL VERBATIM)

add_executable(chipcae_diag_cutcell_memory diag_cutcell_memory.cpp)
target_link_libraries(chipcae_diag_cutcell_memory PRIVATE chipcae::adapt)
target_include_directories(chipcae_diag_cutcell_memory PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_diag_cutcell_memory)
add_test(NAME adapt_cutcell_memory_ledger COMMAND cmake -E env CHIPCAE_CUTCELL_MEMORY_CASE=CALIBRATION CHIPCAE_CUTCELL_MEMORY_OPERATOR=ASSEMBLED $<TARGET_FILE:chipcae_diag_cutcell_memory>)
set_tests_properties(adapt_cutcell_memory_ledger PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)
add_custom_target(chipcae_cutcell_memory_calibration
    COMMAND ctest --test-dir ${CMAKE_BINARY_DIR} -R ^adapt_cutcell_memory_ledger$ --output-on-failure -V -j1
    DEPENDS chipcae_diag_cutcell_memory USES_TERMINAL VERBATIM)
add_custom_target(chipcae_cutcell_memory_smoke
    COMMAND cmake -E env CHIPCAE_CUTCELL_MEMORY_CASE=SMOKE CHIPCAE_CUTCELL_MEMORY_OPERATOR=ASSEMBLED $<TARGET_FILE:chipcae_diag_cutcell_memory>
    DEPENDS chipcae_diag_cutcell_memory USES_TERMINAL VERBATIM)
foreach(_operator IN ITEMS ASSEMBLED CELLPACKED)
    foreach(_case IN ITEMS UNIFORM UNIFORM_FULL GATE)
        add_custom_target(chipcae_cutcell_memory_${_case}_${_operator}
            COMMAND cmake -E env CHIPCAE_CUTCELL_MEMORY_CASE=${_case} CHIPCAE_CUTCELL_MEMORY_OPERATOR=${_operator} $<TARGET_FILE:chipcae_diag_cutcell_memory>
            DEPENDS chipcae_diag_cutcell_memory USES_TERMINAL VERBATIM)
    endforeach()
endforeach()
add_dependencies(chipcae_cutcell_current_all_regression chipcae_diag_cutcell_memory)

add_executable(chipcae_diag_cutcell_apply_profile diag_cutcell_apply_profile.cpp)
target_link_libraries(chipcae_diag_cutcell_apply_profile PRIVATE chipcae::adapt)
target_include_directories(chipcae_diag_cutcell_apply_profile PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)
chipcae_set_warnings(chipcae_diag_cutcell_apply_profile)
add_test(NAME adapt_cutcell_apply_profile_consistency COMMAND cmake -E env
    CHIPCAE_CUTCELL_APPLY_CASE=checks $<TARGET_FILE:chipcae_diag_cutcell_apply_profile>)
set_tests_properties(adapt_cutcell_apply_profile_consistency PROPERTIES
    LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)
add_custom_target(chipcae_cutcell_apply_profile_checks
    COMMAND ctest --test-dir ${CMAKE_BINARY_DIR} -R ^adapt_cutcell_apply_profile_consistency$ --output-on-failure -V -j1
    DEPENDS chipcae_diag_cutcell_apply_profile USES_TERMINAL VERBATIM)
add_dependencies(chipcae_cutcell_current_all_regression chipcae_diag_cutcell_apply_profile)
foreach(_case IN ITEMS ASSEMBLED CELLPACKED COMPARE)
    add_custom_target(chipcae_cutcell_apply_profile_${_case}
        COMMAND cmake -E env CHIPCAE_CUTCELL_APPLY_CASE=${_case} $<TARGET_FILE:chipcae_diag_cutcell_apply_profile>
        DEPENDS chipcae_diag_cutcell_apply_profile USES_TERMINAL VERBATIM)
endforeach()
