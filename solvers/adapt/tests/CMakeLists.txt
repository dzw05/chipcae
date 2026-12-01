foreach(_adapt_case IN ITEMS marking contracts background manufactured)
    add_executable(chipcae_test_adapt_${_adapt_case} test_${_adapt_case}.cpp)
    target_link_libraries(chipcae_test_adapt_${_adapt_case} PRIVATE chipcae::adapt)
    chipcae_set_warnings(chipcae_test_adapt_${_adapt_case})
    add_test(NAME adapt_${_adapt_case} COMMAND chipcae_test_adapt_${_adapt_case})
    set_tests_properties(adapt_${_adapt_case} PROPERTIES
        LABELS "solve;adapt;numerical;tierA;module;owner:M3" TIMEOUT 120)
endforeach()

# Keep target-only build + verification in one queued build slot. The task shim
# propagates its held slot to nested commands; CTest remains serial.
add_custom_target(chipcae_adapt_check
    COMMAND ctest -R "^adapt_" -j1 --output-on-failure -V
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    DEPENDS chipcae_test_adapt_marking chipcae_test_adapt_contracts
            chipcae_test_adapt_background chipcae_test_adapt_manufactured
    USES_TERMINAL)
