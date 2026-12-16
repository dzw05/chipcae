# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 Zhiwei Duan
# tools.vv is the intended Python import surface for these V&V ci-ok tests
# (from tools.vv.warpage_qoi and tools.vv.derive_cards).
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME warpage_qoi_analytic
    COMMAND ${Python3_EXECUTABLE} -m unittest tests.vv.test_warpage_qoi -v)
add_test(NAME trilayer_clt_magnitude
    COMMAND ${Python3_EXECUTABLE} -m unittest tests.vv.test_trilayer_clt -v)
set_tests_properties(warpage_qoi_analytic trilayer_clt_magnitude
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 30)

add_test(NAME vv_result_schema
    COMMAND ${Python3_EXECUTABLE} -m unittest tests.vv.test_result_schema -v)
set_tests_properties(vv_result_schema
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60)
add_subdirectory(calculix_demo_gate)

add_test(NAME vv_f1130_rehearsal_unit
    COMMAND ${Python3_EXECUTABLE} -m unittest tests.vv.test_f1130_rehearsal -v)
set_tests_properties(vv_f1130_rehearsal_unit
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS "vv")

add_test(NAME vv_ctest_skip_audit_unit
    COMMAND ${Python3_EXECUTABLE} -m unittest tests.vv.test_ctest_skip_audit -v)
set_tests_properties(vv_ctest_skip_audit_unit
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME vv_n21_ci_ledger_unit
    COMMAND ${Python3_EXECUTABLE} -m unittest tests.vv.test_n21_ci_ledger -v)
set_tests_properties(vv_n21_ci_ledger_unit
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

# v-int-gci-calc-reference: fixed method IDs, no discovery or skip return code.
add_test(NAME gci_ref_literature
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/vv/run_unittest_strict.py
        --expect 1 tests.vv.test_gci_reference.GciReferenceTests.test_literature)
set_tests_properties(gci_ref_literature
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME gci_ref_closed_form_vs_iterative
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/vv/run_unittest_strict.py
        --expect 1 tests.vv.test_gci_reference.GciReferenceTests.test_closed_form_vs_iterative)
set_tests_properties(gci_ref_closed_form_vs_iterative
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME gci_ref_power_law_mms
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/vv/run_unittest_strict.py
        --expect 1 tests.vv.test_gci_reference.GciReferenceTests.test_power_law_mms)
set_tests_properties(gci_ref_power_law_mms
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME gci_ref_poisson_mms
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/vv/run_unittest_strict.py
        --expect 1 tests.vv.test_gci_reference.GciReferenceTests.test_poisson_mms)
set_tests_properties(gci_ref_poisson_mms
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME gci_ref_p_gates_b156159f
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/vv/run_unittest_strict.py
        --expect 1 tests.vv.test_gci_reference.GciReferenceTests.test_p_gates)
set_tests_properties(gci_ref_p_gates_b156159f
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME gci_ref_failure_branches
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/vv/run_unittest_strict.py
        --expect 2 tests.vv.test_gci_reference.GciReferenceTests.test_failure_branches
        tests.vv.test_gci_reference.GciReferenceTests.test_strict_runner)
set_tests_properties(gci_ref_failure_branches
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME error_report_residual_multiplicative
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/vv/run_unittest_strict.py
        --expect 1 tests.vv.test_error_report_check.ErrorReportTests.test_residual_multiplicative)
set_tests_properties(error_report_residual_multiplicative
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME error_report_sidecar_negative
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/vv/run_unittest_strict.py
        --expect 1 tests.vv.test_error_report_check.ErrorReportTests.test_sidecar_matrix)
set_tests_properties(error_report_sidecar_negative
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)

add_test(NAME vv_mac_highmem_accept_unit
    COMMAND ${Python3_EXECUTABLE} -m unittest tests.vv.test_mac_highmem_accept -v)
set_tests_properties(vv_mac_highmem_accept_unit
    PROPERTIES WORKING_DIRECTORY ${PROJECT_SOURCE_DIR} TIMEOUT 60 LABELS vv)
