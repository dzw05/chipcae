if(CHIPCAE_ENABLE_HDF5)
    chipcae_auto_tests(LIBS chipcae::io LABELS tierA PREFIX iorca_ TIMEOUT 600)
    # Use the repository's JSON parser even when optional JSON I/O is disabled.
    target_include_directories(
        chipcae_autotest_tests_io_results_crash_atomicity_iorca_results_kill SYSTEM PRIVATE
        ${PROJECT_SOURCE_DIR}/desktop/third_party/jsoncons/include)
endif()
