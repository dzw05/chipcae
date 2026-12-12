if(TARGET chipcae_test_product_cli AND MPIEXEC_EXECUTABLE)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME bimetal_fem_vem_timoshenko
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_bimetal_fem_vem.py
                $<TARGET_FILE:chipcae_test_product_cli> ${MPIEXEC_EXECUTABLE} ${PROJECT_SOURCE_DIR})
    set_tests_properties(bimetal_fem_vem_timoshenko PROPERTIES
        TIMEOUT 900 LABELS "vv;numerical;tierA;module;owner:INT"
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1"
        SKIP_RETURN_CODE 77)
endif()
