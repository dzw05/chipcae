if(CHIPCAE_ENABLE_ECAD AND TARGET chipcae-import)
    if(NOT CHIPCAE_ENABLE_JSONCONS OR NOT TARGET chipcae_stack)
        message(FATAL_ERROR "Soldermask opening acceptance requires JSONCONS and chipcae_stack")
    endif()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_opening_test chipcae_autotest_tests_unit_test_import_soldermask_opening_import_soldermask_opening)
    add_executable(${_opening_test} test_soldermask_opening.cpp
        ${PROJECT_SOURCE_DIR}/kernel/src/stack_writer.cpp)
    target_link_libraries(${_opening_test} PRIVATE chipcae::geometry_ecad chipcae_stack jsoncons Clipper2)
    target_include_directories(${_opening_test} PRIVATE ${PROJECT_SOURCE_DIR}/kernel/src)
    target_compile_definitions(${_opening_test} PRIVATE
        CHIPCAE_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
        CHIPCAE_OPENING_STACK_VALIDATION=1 CHIPCAE_ENABLE_JSONCONS=1)
    add_dependencies(${_opening_test} chipcae-import)
    chipcae_set_warnings(${_opening_test})

    set(_opening_products "${CMAKE_CURRENT_BINARY_DIR}/products")
    add_test(NAME import_soldermask_opening_generate
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_soldermask_opening_cli.py
            --generate "${_opening_products}")
    add_test(NAME import_soldermask_opening COMMAND ${_opening_test} "${_opening_products}")
    add_test(NAME import_soldermask_opening_cli
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_soldermask_opening_cli.py -v)
    set_tests_properties(import_soldermask_opening_generate import_soldermask_opening
        import_soldermask_opening_cli PROPERTIES LABELS tierA TIMEOUT 120)
    set_tests_properties(import_soldermask_opening_generate import_soldermask_opening_cli PROPERTIES
        ENVIRONMENT "CHIPCAE_IMPORT_EXE=$<TARGET_FILE:chipcae-import>;CHIPCAE_SOURCE_DIR=${PROJECT_SOURCE_DIR}")
    set_tests_properties(import_soldermask_opening_generate PROPERTIES
        FIXTURES_SETUP soldermask_opening_products)
    set_tests_properties(import_soldermask_opening PROPERTIES
        FIXTURES_REQUIRED soldermask_opening_products)
endif()
