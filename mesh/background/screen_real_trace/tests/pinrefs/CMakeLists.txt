cmake_minimum_required(VERSION 3.20)
project(ipc_pinrefs NONE)
enable_testing()
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
add_test(NAME ipc_pinrefs COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/test_pinrefs.py)
set_tests_properties(ipc_pinrefs PROPERTIES TIMEOUT 30 LABELS "screen;mesh;tierA")

add_test(NAME ipc_endpoint_copper COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/test_copper_union.py)
set_tests_properties(ipc_endpoint_copper PROPERTIES TIMEOUT 30 LABELS "screen;mesh;tierA")

add_test(NAME ipc_via_contact COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/test_via_contact.py)
set_tests_properties(ipc_via_contact PROPERTIES TIMEOUT 30 LABELS "screen;mesh;tierA")

add_test(NAME ipc_connection_contact COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/test_connection_contact.py)
set_tests_properties(ipc_connection_contact PROPERTIES TIMEOUT 30 LABELS "screen;mesh;tierA")
