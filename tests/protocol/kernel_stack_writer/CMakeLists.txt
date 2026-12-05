if(CHIPCAE_ENABLE_JSONCONS)
    chipcae_auto_tests(LIBS chipcae_stack LABELS tierA PREFIX kswh_ TIMEOUT 240)
    foreach(test file_sha256 stack_writer_stream)
        target_compile_definitions(chipcae_autotest_tests_protocol_kernel_stack_writer_kswh_${test}
            PRIVATE CHIPCAE_ENABLE_JSONCONS=1)
        target_link_libraries(chipcae_autotest_tests_protocol_kernel_stack_writer_kswh_${test}
            PRIVATE jsoncons)
    endforeach()
endif()
