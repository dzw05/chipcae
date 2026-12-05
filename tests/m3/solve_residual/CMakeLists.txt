if(NOT (CHIPCAE_ENABLE_JSONCONS AND CHIPCAE_ENABLE_MFEM AND MFEM_USE_PETSC))
    return()
endif()

add_library(chipcae_solve_residual
    ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src/result_solve_residual.cpp)
target_include_directories(chipcae_solve_residual PRIVATE
    ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src)
target_link_libraries(chipcae_solve_residual PRIVATE chipcae::fvm jsoncons)
target_compile_features(chipcae_solve_residual PRIVATE cxx_std_20)
chipcae_set_warnings(chipcae_solve_residual)

chipcae_auto_tests(LIBS chipcae_solve_residual chipcae::fvm jsoncons
    LABELS "solve;numerical;tierA;module;owner:M3" PREFIX solve_residual_ TIMEOUT 180)
foreach(_case ksp balance result_json)
    set(_target chipcae_autotest_tests_m3_solve_residual_solve_residual_${_case})
    target_include_directories(${_target} PRIVATE
        ${PROJECT_SOURCE_DIR}/apps/chipcae-solve/src)
    target_compile_features(${_target} PRIVATE cxx_std_20)
endforeach()
