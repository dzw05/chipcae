# #598 RB1 inventory refusal test, rewritten to #608 PENDING semantics (argc==2 for PENDING,
# reason-only PENDING_REASON for a given path). Unsigned builds only: the compiled default
# inventory is a 0-byte file. Every call must exit exactly 1, print the exact diagnostic
# and never print the Reader success marker.
set(work "${CMAKE_CURRENT_BINARY_DIR}/rb1-inventory-missing-test")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${work}")
set(empty_inventory "${work}/empty.md")
set(forged_inventory "${work}/forged.md")
set(absent_inventory "${work}/absent.md")
file(WRITE "${empty_inventory}" "")
file(WRITE "${forged_inventory}" "| 稳定 die ID | host_si |\n| 显式源 ID | host_si.src.-z.1 |\n")
set(reason "PENDING: signed RB1 inventory missing (empty; set CHIPCAE_RB1_STABLE_IDS_FILE)")
# kind | mode | inventory argument (- = none) | exact expected diagnostic
# @REASON@ stands for ${reason}; it contains a semicolon, which would split a CMake list item.
set(cases
    "missing|PENDING_REASON|${absent_inventory}|PENDING_REASON: inventory not readable"
    "empty_default|PENDING|-|@REASON@"
    "empty_given|PENDING_REASON|${empty_inventory}|@REASON@"
    "extra_argument_empty|PENDING|${empty_inventory}|PENDING: extra arguments rejected"
    "extra_argument_blank|PENDING||PENDING: extra arguments rejected"
    "forged_reason|PENDING_REASON|${forged_inventory}|PENDING_REASON: only a 0-byte inventory is accepted"
    "forged_pending|PENDING|${forged_inventory}|PENDING: extra arguments rejected")
foreach(case IN LISTS cases)
    string(REPLACE "|" ";" parts "${case}")
    list(LENGTH parts n)
    list(GET parts 0 kind)
    list(GET parts 1 mode)
    list(GET parts 2 inv)
    list(GET parts 3 expect)
    if(NOT n EQUAL 4)
        message(FATAL_ERROR "malformed case ${case}")
    endif()
    if(expect STREQUAL "@REASON@")
        set(expect "${reason}")
    endif()
    if(inv STREQUAL "-")
        execute_process(COMMAND "${program}" "${mode}"
            RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    else()
        execute_process(COMMAND "${program}" "${mode}" "${inv}"
            RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    endif()
    if(NOT result STREQUAL "1" OR NOT output STREQUAL "" OR NOT error STREQUAL "${expect}\n")
        message(FATAL_ERROR "${kind} inventory: exit=${result}, stdout=${output}, stderr=${error}")
    endif()
    if("${output}${error}" MATCHES "Reader rc=")
        message(FATAL_ERROR "${kind} inventory: unexpected Reader success marker")
    endif()
endforeach()
file(REMOVE_RECURSE "${work}")
message(STATUS "signed RB1 inventory missing")
