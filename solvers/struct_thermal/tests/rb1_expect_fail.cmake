# Runs the RB1 explicit6 binary and requires exit code exactly 1 plus the expected reason.
execute_process(COMMAND "${EXE}" "${MODE}" "${INV}"
    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc STREQUAL "1")
    message(FATAL_ERROR "expected exit 1, got '${rc}': ${out}${err}")
endif()
if(NOT "${out}${err}" MATCHES "${EXPECT}")
    message(FATAL_ERROR "expected reason '${EXPECT}', got: ${out}${err}")
endif()
message(STATUS "rejected as expected (rc=1): ${err}")
