chipcae_auto_tests(LIBS chipcae::io LABELS tierA PREFIX evscan_ TIMEOUT 240)

# Compile the read_record probe with the library's event-log object. The test
# links chipcae::io normally; it neither replaces allocators nor defines IO APIs.
set_property(SOURCE "${PROJECT_SOURCE_DIR}/io/src/event_log.cpp"
    TARGET_DIRECTORY chipcae_io APPEND PROPERTY COMPILE_DEFINITIONS EVSCAN_READ_RECORD_PROBE=1)
set_property(SOURCE "${PROJECT_SOURCE_DIR}/io/src/event_log.cpp"
    TARGET_DIRECTORY chipcae_io APPEND PROPERTY COMPILE_OPTIONS
    -include "${CMAKE_CURRENT_SOURCE_DIR}/test_completion_scan.cpp")

# Gate measurements by the active configuration, including multi-config generators.
target_compile_definitions(
    chipcae_autotest_tests_io_eventlog_completion_scan_evscan_completion_scan
    PRIVATE EVSCAN_RELEASE_ACCEPTANCE=$<CONFIG:Release>
)
