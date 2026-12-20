if(TARGET chipcae_test_product_cli AND MPIEXEC_EXECUTABLE)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME iosp_product_io_stats
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_io_stats_product_run.py
                $<TARGET_FILE:chipcae_test_product_cli> ${MPIEXEC_EXECUTABLE}
                ${PROJECT_SOURCE_DIR}/tests/io/io_stats_export/fixture/check.py)
    set_tests_properties(iosp_product_io_stats PROPERTIES
        TIMEOUT 300 LABELS "io;tierA;module;owner:M5"
        ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1")
endif()
