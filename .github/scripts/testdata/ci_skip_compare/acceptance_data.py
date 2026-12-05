"""Literal historical acceptance names from brief/run 45952932496.

This is test data, not a runtime registry or an exemption list.
"""

CATEGORY_1 = frozenset((
    "assembly_confirmation_cli",
    "assembly_no_occt",
    "chain_ipc_uncut_chain",
    "contract_output_solver",
    "cpack_tgz",
    "cutbim_cut_bimetal",
    "e2e_cut_unsupported_material_layer",
    "ecaddiff_import_pair",
    "f1130_uncut_cli_e2e",
    "fvm_fvm_case_e2e",
    "import_assembly_accept",
    "import_assembly_accept_default",
    "import_assembly_cf_chain",
    "import_assembly_display_only",
    "import_assembly_exit6",
    "import_assembly_polyset_dir",
    "import_assembly_reject",
    "import_assembly_runtime_assets",
    "import_assembly_split_report",
    "import_assembly_usage",
    "infra_ompi_singleton_startup",
    "install_smoke",
    "mesh_hash_preview_np",
    "odbcli_odbpp_cli_e2e",
    "solve_stack_material_aliases",
))

CATEGORY_2 = frozenset((
    "cut_results_serial",
    "e2e_cylinder_volume",
    "e2e_step_box_parts",
    "e2e_step_ring_chamfer_lid",
    "e2e_step_tier_c_parts",
    "fixture_recording",
    "import_assembly_odbpp_unavailable",
    "integration_step_parts_e2e_placeholder",
    "jobmgr_cli_errors",
    "jobmgr_cli_help_version",
    "jobmgr_cli_submit_get_list",
    "jobmgr_cli_wait_terminal",
    "jobmgr_local_calls",
    "jobmgr_local_cancel",
    "jobmgr_local_desktop_parity",
    "jobmgr_local_launch_e2e",
    "jobmgr_local_layout",
    "jobmgr_local_poll",
    "jobmgr_local_profile",
    "jobmgr_local_recovery",
    "jobmgr_local_snapshot_stream",
    "jobmgr_local_state_machine",
    "jobmgr_local_stop_roundtrip",
    "material_T24",
    "realcase_real_case_assembly",
    "realcase_real_case_thermal",
    "realcase_real_case_warpage",
    "reportfields_step_box_a1",
    "unit_assembly_placeholder",
    "vvccx_regen_l1",
))

CATEGORY_3 = frozenset((
    "e2e_derived_chamfer_lid",
    "e2e_real_bulk_parts",
    "material_T25",
    "material_cu_mix_cuda",
    "material_tableview_single_point_cuda",
))

DEFERRED = frozenset((
    "material_T24", "unit_assembly_placeholder", "integration_step_parts_e2e_placeholder",
))

OCCT_REASSIGNED = frozenset((
    "import_assembly_accept", "import_assembly_accept_default",
    "import_assembly_exit6", "import_assembly_split_report",
))

GROUPS = {
    "petsc-fvm-gate": CATEGORY_1 - OCCT_REASSIGNED,
    "occt-step-gate": OCCT_REASSIGNED | frozenset((
        "e2e_cylinder_volume", "e2e_step_box_parts", "e2e_step_ring_chamfer_lid",
        "e2e_step_tier_c_parts", "fixture_recording", "reportfields_step_box_a1",
    )),
    "jobmgr-protobuf-gate": frozenset((
        "jobmgr_cli_errors",
        "jobmgr_cli_help_version",
        "jobmgr_cli_submit_get_list",
        "jobmgr_cli_wait_terminal",
        "jobmgr_local_calls",
        "jobmgr_local_cancel",
        "jobmgr_local_desktop_parity",
        "jobmgr_local_launch_e2e",
        "jobmgr_local_layout",
        "jobmgr_local_poll",
        "jobmgr_local_profile",
        "jobmgr_local_recovery",
        "jobmgr_local_snapshot_stream",
        "jobmgr_local_state_machine",
        "jobmgr_local_stop_roundtrip",
    )),
    "vtk-cut-results-gate": frozenset(("cut_results_serial",)),
    "vvccx-ccx-gate": frozenset(("vvccx_regen_l1",)),
    "realcase-synthetic-gate": frozenset((
        "realcase_real_case_assembly", "realcase_real_case_thermal", "realcase_real_case_warpage",
    )),
    "ecad-odbpp-negative-gate": frozenset(("import_assembly_odbpp_unavailable",)),
}
BASELINE = CATEGORY_1 | CATEGORY_2 | CATEGORY_3
