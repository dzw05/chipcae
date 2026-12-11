if(TARGET chipcae_test_product_cli AND MPIEXEC_EXECUTABLE)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME iotmc_thermo_mech_chain
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_thermo_mech_chain.py
                $<TARGET_FILE:chipcae_test_product_cli> ${MPIEXEC_EXECUTABLE})
    set_tests_properties(iotmc_thermo_mech_chain PROPERTIES
        TIMEOUT 300 LABELS "io;numerical;tierA;module;owner:M5"
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
endif()
