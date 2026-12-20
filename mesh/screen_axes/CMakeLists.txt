cmake_minimum_required(VERSION 3.20)
project(chipcae_screen_axes LANGUAGES CXX)
option(CHIPCAE_BUILD_TESTS "Build screen mesh acceptance tests" OFF)
option(CHIPCAE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

function(screen_axes_warnings target)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<AND:$<BOOL:${CHIPCAE_WARNINGS_AS_ERRORS}>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-Werror>
        $<$<AND:$<BOOL:${CHIPCAE_WARNINGS_AS_ERRORS}>,$<CXX_COMPILER_ID:MSVC>>:/WX>)
endfunction()

add_library(chipcae_screen_axes_v1 STATIC
    src/validate.cpp src/axes.cpp src/blocks.cpp src/topology.cpp)
add_library(chipcae::screen_axes_v1 ALIAS chipcae_screen_axes_v1)
target_compile_features(chipcae_screen_axes_v1 PUBLIC cxx_std_20)
target_include_directories(chipcae_screen_axes_v1 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
screen_axes_warnings(chipcae_screen_axes_v1)

if(CHIPCAE_BUILD_TESTS)
    enable_testing()
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    set(vectors "${CMAKE_CURRENT_BINARY_DIR}/vectors")
    add_custom_command(OUTPUT "${vectors}/fixture.hpp"
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/generate.py"
                --output-dir "${vectors}"
        DEPENDS fixtures/generate.py fixtures/case-v3-mesh.json fixtures/non-square-index.json
        VERBATIM)
    add_executable(screen_axes_tests tests/mesh_axes.cpp tests/capacity.cpp tests/validation.cpp
                   tests/allocations.cpp "${vectors}/fixture.hpp")
    target_include_directories(screen_axes_tests PRIVATE "${vectors}")
    target_link_libraries(screen_axes_tests PRIVATE chipcae::screen_axes_v1)
    screen_axes_warnings(screen_axes_tests)

    # Capture actual library sources and link edges for the construction-path check.
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mesh-target.cmake" CONTENT
"set(sources [[$<TARGET_PROPERTY:chipcae_screen_axes_v1,SOURCES>]])
set(links [[$<TARGET_PROPERTY:chipcae_screen_axes_v1,LINK_LIBRARIES>]])
set(interface_links [[$<TARGET_PROPERTY:chipcae_screen_axes_v1,INTERFACE_LINK_LIBRARIES>]])
")
    configure_file(tests/cmake_consumer/project.cmake.in consumer-src/CMakeLists.txt COPYONLY)
    add_test(NAME screen_mesh_axes
        COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_checks.py"
                "$<TARGET_FILE:screen_axes_tests>" "${CMAKE_GENERATOR}" "$<CONFIG>" "${CMAKE_BINARY_DIR}")
    set_tests_properties(screen_mesh_axes PROPERTIES
        TIMEOUT 180 LABELS "screen;mesh;tierA;numerical")
endif()
