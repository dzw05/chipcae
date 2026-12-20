chipcae_auto_tests(LIBS chipcae::geometry chipcae_mesh_cut LABELS tierA TIMEOUT 60)
target_compile_options(chipcae_autotest_tests_unit_region_ls_region_cut_unions PRIVATE
  $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>)
target_compile_options(chipcae_autotest_tests_unit_region_ls_convex_pieces PRIVATE
  $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>)
# cut_scale_sparse probes contraction in its own TU to pick the frozen x86 baseline
# profile; it must match chipcae_mesh_cut, which is built with contraction off.
target_compile_options(chipcae_autotest_tests_unit_region_ls_cut_scale_sparse PRIVATE
  $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(cut_exact_oracle_dump cut_exact_oracle_dump.cpp)
target_link_libraries(cut_exact_oracle_dump PRIVATE chipcae::geometry chipcae_mesh_cut)
chipcae_set_warnings(cut_exact_oracle_dump)
target_compile_options(cut_exact_oracle_dump PRIVATE
  $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>)
if(CHIPCAE_ENABLE_MFEM)
  target_link_libraries(cut_exact_oracle_dump PRIVATE chipcae_mesh_mfem)
  target_compile_definitions(cut_exact_oracle_dump PRIVATE CHIPCAE_ENABLE_MFEM=1)
endif()
# Exercise the frozen observer's otherwise-unused helpers without changing the
# fixture or relaxing this target's warnings.
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/cut_union_dump_actual.cpp CONTENT [=[
#define main cut_union_fixture_main
#include "@PROJECT_SOURCE_DIR@/tests/contract/fixtures/cut-union-1.0/dump_actual.cpp"
#undef main

int main() {
    near(norm(cross({1, 0, 0}, {0, 1, 0})), 1, 1e-14, "fixture unit normal");
    near(area({{0, 0}, {1, 0}, {0, 1}}), .5, 1e-14, "fixture triangle area");
    check(box_edge({0, 0}, {0, .02}) && !box_edge({.01, 0}, {.01, .02}), "fixture box edge");
    return cut_union_fixture_main();
}
]=] @ONLY)
add_executable(cut_union_dump_actual ${CMAKE_CURRENT_BINARY_DIR}/cut_union_dump_actual.cpp)
target_include_directories(cut_union_dump_actual PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cut_union_dump_actual PRIVATE chipcae::geometry chipcae_mesh_cut)
chipcae_set_warnings(cut_union_dump_actual)
# The mesh CI job builds k1_cut explicitly before running all mesh-labelled tests.
add_dependencies(k1_cut cut_exact_oracle_dump cut_union_dump_actual)
if(TARGET chipcae_test_mesh_prism_cells)
  add_dependencies(k1_cut chipcae_test_mesh_prism_cells)
endif()
set(_oracle_groups levels variants aniso)
if(CHIPCAE_ENABLE_MFEM)
  list(APPEND _oracle_groups fem)
endif()
foreach(_group IN LISTS _oracle_groups)
  file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/cut_exact_oracle/${_group})
  add_test(NAME mesh_cut_exact_oracle_${_group} COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/cut_exact_oracle_compare.py
    --dump $<TARGET_FILE:cut_exact_oracle_dump> --group ${_group}
    --workdir ${CMAKE_CURRENT_BINARY_DIR}/cut_exact_oracle/${_group})
  set_tests_properties(mesh_cut_exact_oracle_${_group} PROPERTIES
    LABELS "mesh;tierA;oracle" TIMEOUT 300 SKIP_RETURN_CODE 77
    ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")
endforeach()
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/cut_exact_oracle/union)
add_test(NAME mesh_cut_union_actual COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/cut_union_actual.py --dump $<TARGET_FILE:cut_union_dump_actual>
  --checker ${PROJECT_SOURCE_DIR}/tests/contract/fixtures/cut-union-1.0/check.py
  --out ${CMAKE_CURRENT_BINARY_DIR}/cut_exact_oracle/union/actual.json)
set_tests_properties(mesh_cut_union_actual cut_exact_oracle_selftest PROPERTIES
  LABELS "mesh;tierA;oracle" TIMEOUT 300 SKIP_RETURN_CODE 77)
set_property(TEST mesh_cut_union_actual cut_exact_oracle_selftest APPEND PROPERTY
  ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1")

# Run the C++ arithmetic through the existing self-test, alongside JSON checks.
set_property(TEST cut_exact_oracle_selftest APPEND PROPERTY ENVIRONMENT
  "CHIPCAE_EXACT_ACCUM_DUMP=$<TARGET_FILE:cut_exact_oracle_dump>")

# Mesh CI builds k1_cut explicitly; build and label the shared-face test with it.
add_dependencies(k1_cut chipcae_autotest_tests_unit_region_ls_mesh_shared_face_opening)
set_tests_properties(mesh_shared_face_opening PROPERTIES LABELS "mesh;cut;tierA" TIMEOUT 60)
if(CHIPCAE_ENABLE_MFEM)
  target_link_libraries(chipcae_autotest_tests_unit_region_ls_mesh_shared_face_opening PRIVATE chipcae_mesh_mfem)
  target_compile_definitions(chipcae_autotest_tests_unit_region_ls_mesh_shared_face_opening PRIVATE CHIPCAE_ENABLE_MFEM=1)
endif()

# Freeze the available bytes across subprocesses, including MPI and bytewise replays.
set_property(TEST preview_event_stream preview_copper_role
  APPEND PROPERTY ENVIRONMENT "CHIPCAE_AVAILABLE_MEMORY_BYTES=268435456")
