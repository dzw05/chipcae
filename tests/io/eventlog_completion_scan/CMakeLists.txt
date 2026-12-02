chipcae_auto_tests(LIBS chipcae::io LABELS tierA PREFIX evscan_ TIMEOUT 240)

# Gate measurements by the active configuration, including multi-config generators.
target_compile_definitions(
    chipcae_autotest_tests_io_eventlog_completion_scan_evscan_completion_scan
    PRIVATE EVSCAN_RELEASE_ACCEPTANCE=$<CONFIG:Release>
)
