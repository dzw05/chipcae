# Contract roundtrips require JSONCONS as well as ECAD and the importer.
# Keep the chipcae_stack prerequisite inside the same acceptance guard so that
# JSONCONS-disabled builds retain their optional-dependency configuration.
if(CHIPCAE_ENABLE_ECAD AND TARGET chipcae-import AND CHIPCAE_ENABLE_JSONCONS)
    if(NOT TARGET chipcae_stack)
        message(FATAL_ERROR "Soldermask opening acceptance requires chipcae_stack; report the missing dependency to the module owner")
    endif()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    chipcae_auto_tests(LIBS chipcae::geometry_ecad LABELS tierA TIMEOUT 120 PREFIX import_)
    set(_opening_test chipcae_autotest_tests_unit_test_import_soldermask_opening_import_soldermask_opening)
    target_sources(${_opening_test} PRIVATE ${PROJECT_SOURCE_DIR}/kernel/src/stack_writer.cpp)
    target_link_libraries(${_opening_test} PRIVATE chipcae_stack jsoncons Clipper2)
    target_include_directories(${_opening_test} PRIVATE ${PROJECT_SOURCE_DIR}/kernel/src)
    target_compile_definitions(${_opening_test} PRIVATE
        CHIPCAE_SOLDERMASK_OPENING_STACK_VALIDATION=1 CHIPCAE_ENABLE_JSONCONS=1)
    add_dependencies(${_opening_test} chipcae-import)

    set(_opening_products "${CMAKE_CURRENT_BINARY_DIR}/products")
    add_test(NAME import_soldermask_opening_generate
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_soldermask_opening_cli.py
            --generate "${_opening_products}")
    set_tests_properties(import_soldermask_opening_generate import_soldermask_opening
        import_soldermask_opening_cli PROPERTIES LABELS tierA TIMEOUT 120)
    set_tests_properties(import_soldermask_opening_generate import_soldermask_opening_cli PROPERTIES
        ENVIRONMENT "CHIPCAE_IMPORT_EXE=$<TARGET_FILE:chipcae-import>;CHIPCAE_SOURCE_DIR=${PROJECT_SOURCE_DIR}")
    set_tests_properties(import_soldermask_opening_generate PROPERTIES
        FIXTURES_SETUP soldermask_opening_products)
    set_tests_properties(import_soldermask_opening PROPERTIES
        FIXTURES_REQUIRED soldermask_opening_products
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    set_tests_properties(import_soldermask_opening_cli PROPERTIES
        FIXTURES_REQUIRED soldermask_opening_products)
    set_property(TEST import_soldermask_opening_cli APPEND PROPERTY ENVIRONMENT
        "CHIPCAE_SOLDERMASK_OPENING_PRODUCTS=${_opening_products}")
    # With no value, set_property clears the helper's SKIP_RETURN_CODE=77.
    # Missing Python prerequisites must fail this acceptance instead of skipping it.
    set_property(TEST import_soldermask_opening_cli PROPERTY SKIP_RETURN_CODE)
endif()
