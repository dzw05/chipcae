if(NOT CHIPCAE_ENABLE_JSONCONS)
    return()
endif()

add_library(chipcae_mesh_convergence
    ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src/result_mesh_convergence.cpp)
target_include_directories(chipcae_mesh_convergence PRIVATE
    ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src)
target_link_libraries(chipcae_mesh_convergence PRIVATE chipcae::adapt jsoncons)
chipcae_set_warnings(chipcae_mesh_convergence)

chipcae_auto_tests(LIBS chipcae_mesh_convergence chipcae::adapt jsoncons
    LABELS "solve;adapt;numerical;tierA;module;owner:M3"
    PREFIX solve_mesh_convergence_ TIMEOUT 180)

foreach(_case IN ITEMS gci result_json)
    target_include_directories(
        chipcae_autotest_tests_m3_mesh_convergence_solve_mesh_convergence_${_case}
        PRIVATE ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src)
endforeach()
