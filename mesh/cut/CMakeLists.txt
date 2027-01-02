add_library(chipcae_mesh_cut src/outline_cut.cpp src/plane_cut.cpp src/cut_layer.cpp src/region_level_set.cpp src/region_cut.cpp src/convex_pieces.cpp)
target_sources(chipcae_mesh_cut PRIVATE src/prism_cells.cpp)
target_include_directories(chipcae_mesh_cut PUBLIC include)
target_link_libraries(chipcae_mesh_cut PUBLIC chipcae_mesh_background)
chipcae_set_warnings(chipcae_mesh_cut)
target_compile_options(chipcae_mesh_cut PRIVATE
  $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>)

if(CHIPCAE_BUILD_TESTS)
    add_executable(chipcae_test_mesh_prism_cells tests/prism_cells.cpp)
    target_include_directories(chipcae_test_mesh_prism_cells PRIVATE src)
    target_link_libraries(chipcae_test_mesh_prism_cells PRIVATE chipcae_mesh_cut)
    chipcae_set_warnings(chipcae_test_mesh_prism_cells)
    target_compile_options(chipcae_test_mesh_prism_cells PRIVATE
      $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>)
    foreach(case export merge_threshold merge_priority merge_layer_guard merge_topology
                 merge_invalid merge_conservation merge_contract_fixture merge_robustness
                 from_cut_line from_cut_slant from_cut_noop from_cut_invalid
                 from_cut_determinism from_cut_fixture)
        add_test(NAME mesh_prism_${case} COMMAND chipcae_test_mesh_prism_cells ${case})
        set_tests_properties(mesh_prism_${case} PROPERTIES
            TIMEOUT 60 LABELS "mesh;cut;numerical"
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
    endforeach()
endif()
