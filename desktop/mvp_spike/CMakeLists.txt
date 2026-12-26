cmake_minimum_required(VERSION 3.28)
project(MvpSpike LANGUAGES C CXX)
enable_testing()
set(CHIPCAE_BUILD_TESTS ON)
add_subdirectory(../screen_compare_view compare)
add_subdirectory(../screen_revision_editor editor)
add_subdirectory(../../io/screen_compare codec)
add_library(mvp_readback readback.cpp bc6.cpp)
target_compile_features(mvp_readback PUBLIC cxx_std_20)
target_link_libraries(mvp_readback PUBLIC screen_compare_view screen_compare)
target_compile_options(mvp_readback PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_executable(mvp_spike_compare_readback test.cpp)
target_link_libraries(mvp_spike_compare_readback PRIVATE mvp_readback)
target_compile_definitions(mvp_spike_compare_readback PRIVATE FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/../../io/screen_compare/fixtures")
add_test(NAME mvp_spike_compare_readback COMMAND mvp_spike_compare_readback)
set_tests_properties(mvp_spike_compare_readback PROPERTIES TIMEOUT 120 LABELS "screen;M7;tierA" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(mvp_spike_diagnostic diagnostic.cpp)
target_link_libraries(mvp_spike_diagnostic PRIVATE mvp_readback)
add_executable(mvp_spike_bridge_test bridge_test.cpp)
target_link_libraries(mvp_spike_bridge_test PRIVATE mvp_readback)
target_compile_options(mvp_spike_bridge_test PRIVATE -Wall -Wextra -Wpedantic -Werror)
foreach(kind positive negative)
    add_test(NAME mvp_spike_single_${kind}
        COMMAND mvp_spike_bridge_test single-${kind}
        "${CMAKE_CURRENT_SOURCE_DIR}/../../io/screen_compare/fixtures/comparison.json")
    set_tests_properties(mvp_spike_single_${kind} PROPERTIES TIMEOUT 120
        LABELS "screen;M7;tierA" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()
set(MVP_SEALED_COMPARISON "" CACHE FILEPATH "Read-only sealed 18W comparison envelope")
set(MVP_SEALED_FIELDS "" CACHE PATH "Read-only sealed 18W A.field and B.field directory")
if(MVP_SEALED_COMPARISON AND MVP_SEALED_FIELDS)
    foreach(kind positive negative)
        add_test(NAME mvp_spike_double_${kind}
            COMMAND mvp_spike_bridge_test double-${kind}
            "${MVP_SEALED_COMPARISON}" "${MVP_SEALED_FIELDS}")
        set_tests_properties(mvp_spike_double_${kind} PROPERTIES TIMEOUT 120
            LABELS "screen;M7;tierA" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endforeach()
endif()

# 诊断，非真实未知输入验收。Derived offline copies stay in the run directory.
set(MVP_DIAGNOSTIC_RUN_DIR "" CACHE PATH "Directory for diagnostic envelope copies")
if(MVP_SEALED_COMPARISON AND MVP_SEALED_FIELDS AND MVP_DIAGNOSTIC_RUN_DIR)
    foreach(kind reversed missing)
        add_test(NAME mvp_spike_double_${kind}
            COMMAND mvp_spike_bridge_test double-${kind}
            "${MVP_SEALED_COMPARISON}" "${MVP_SEALED_FIELDS}" "${MVP_DIAGNOSTIC_RUN_DIR}")
        set_tests_properties(mvp_spike_double_${kind} PROPERTIES TIMEOUT 120
            LABELS "screen;M7;tierA" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endforeach()
endif()

add_executable(mvp_spike_bc6 tests/bc6_test.cpp)
target_include_directories(mvp_spike_bc6 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mvp_spike_bc6 PRIVATE mvp_readback)
target_compile_options(mvp_spike_bc6 PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(mvp_spike_bc6 PRIVATE BC6_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
add_test(NAME mvp_spike_bc6 COMMAND mvp_spike_bc6)
set_tests_properties(mvp_spike_bc6 PROPERTIES TIMEOUT 120 LABELS "screen;M7;tierA")
