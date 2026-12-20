cmake_minimum_required(VERSION 3.20)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(screen_trace_real LANGUAGES C CXX)
    option(CHIPCAE_BUILD_TESTS "Build the trace acceptance test" ON)
    option(CHIPCAE_WARNINGS_AS_ERRORS "Treat warnings as errors" ON)
    enable_testing()
endif()

get_filename_component(_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(CHIPCAE_TRACE_ROOT "${_root}" CACHE PATH "Reviewed ChipCAE source tree")
set(CHIPCAE_TRACE_INCLUDE "${CHIPCAE_TRACE_ROOT}/mesh/background/include" CACHE PATH
    "Mapper development headers")
set(CHIPCAE_TRACE_IO_INCLUDE "${CHIPCAE_TRACE_ROOT}/io/include" CACHE PATH "ChipCAE IO headers")
set(CHIPCAE_TRACE_STACK_SCHEMA "${CHIPCAE_TRACE_ROOT}/schema/stack-0.2.schema.json"
    CACHE FILEPATH "Matching stack schema")
set(_header "${CHIPCAE_TRACE_INCLUDE}/chipcae/mesh/background/trace_mapping.hpp")
foreach(_file IN ITEMS "${_header}" "${CHIPCAE_TRACE_STACK_SCHEMA}"
                       "${CHIPCAE_TRACE_IO_INCLUDE}/chipcae/io/file_sha256.hpp")
    if(NOT EXISTS "${_file}")
        message(FATAL_ERROR "screen-trace-real requires reviewed map_traces and ECAD development files. Missing ${_file}")
    endif()
endforeach()
file(SHA256 "${_header}" _header_sha)
message(STATUS "screen-trace-real mapper header ${_header} SHA256=${_header_sha}")

# Only bring in libraries on the import path. These subdirectories use
# PROJECT_SOURCE_DIR to locate their sibling headers and schema sources.
function(trace_source_dependencies)
    set(PROJECT_SOURCE_DIR "${CHIPCAE_TRACE_ROOT}")
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(CHIPCAE_ENABLE_JSONCONS ON)
    set(CHIPCAE_ENABLE_ECAD ON)
    # Keep unrelated repository tests out of the standalone leaf registry.
    set(CHIPCAE_BUILD_TESTS OFF)
    include("${PROJECT_SOURCE_DIR}/cmake/ChipcaeWarnings.cmake")
    include("${PROJECT_SOURCE_DIR}/cmake/ChipcaeDependencies.cmake")
    foreach(_dir IN ITEMS core geometry geometry/ecad mesh/background)
        add_subdirectory("${PROJECT_SOURCE_DIR}/${_dir}" "deps/${_dir}" EXCLUDE_FROM_ALL)
    endforeach()
endfunction()

if(NOT TARGET chipcae_mesh_background AND DEFINED chipcae_DIR)
    find_package(chipcae CONFIG REQUIRED)
elseif(NOT TARGET chipcae_mesh_background)
    if(NOT EXISTS "${CHIPCAE_TRACE_ROOT}/mesh/background/src/trace_mapping.cpp")
        message(FATAL_ERROR "Missing reviewed map_traces source in CHIPCAE_TRACE_ROOT")
    endif()
    if(NOT CMAKE_C_COMPILER_LOADED)
        enable_language(C)
    endif()
    trace_source_dependencies()
endif()
foreach(_lib IN ITEMS chipcae_mesh_background chipcae::geometry_ecad chipcae_stack jsoncons)
    if(NOT TARGET ${_lib})
        message(FATAL_ERROR "screen-trace-real needs ${_lib} with ECAD and JSONCONS enabled")
    endif()
endforeach()
get_target_property(_imported chipcae_mesh_background IMPORTED)
if(_imported)
    include(CheckCXXSourceCompiles)
    include(CMakePushCheckState)
    cmake_push_check_state(RESET)
    set(CMAKE_REQUIRED_INCLUDES "${CHIPCAE_TRACE_INCLUDE}")
    set(CMAKE_REQUIRED_LIBRARIES chipcae_mesh_background)
    set(CMAKE_CXX_STANDARD 20)
    unset(TRACE_MAPPER_LINKS CACHE)
    check_cxx_source_compiles([=[
        #include <chipcae/mesh/background/trace_mapping.hpp>
        int main() {
            using namespace chipcae::mesh::trace;
            return map_traces({}, {}, {}, {}, {}, Kind::scalar, "") ? 0 : 1;
        }
    ]=] TRACE_MAPPER_LINKS)
    cmake_pop_check_state()
    if(NOT TRACE_MAPPER_LINKS)
        message(FATAL_ERROR "Installed mapper does not link map_traces")
    endif()
else()
    get_target_property(_sources chipcae_mesh_background SOURCES)
    if(NOT "${_sources}" MATCHES "(^|/|;)trace_mapping[.]cpp(;|$)")
        message(FATAL_ERROR "chipcae_mesh_background lacks map_traces. Enable ECAD in the reviewed tree")
    endif()
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mapper-$<CONFIG>.txt"
     CONTENT "header=${_header}\nsha256=${_header_sha}\nlibrary=$<TARGET_FILE:chipcae_mesh_background>\n")

function(trace_warnings target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Werror -ffp-contract=off>
        $<$<CXX_COMPILER_ID:MSVC>:/W4 /WX>)
endfunction()

add_library(screen_trace_real_v1 STATIC
    src/manifest.cpp src/ecad_adapter.cpp src/trace_adapter.cpp src/evidence.cpp)
trace_warnings(screen_trace_real_v1)
target_include_directories(screen_trace_real_v1 PUBLIC include
    PRIVATE "${CHIPCAE_TRACE_INCLUDE}" "${CHIPCAE_TRACE_IO_INCLUDE}")
target_compile_definitions(screen_trace_real_v1 PRIVATE
    SCREEN_TRACE_STACK_SCHEMA="${CHIPCAE_TRACE_STACK_SCHEMA}")
target_link_libraries(screen_trace_real_v1 PUBLIC chipcae_stack jsoncons
    PRIVATE chipcae_mesh_background chipcae::geometry_ecad)
add_executable(screen-trace-real src/main.cpp)
trace_warnings(screen-trace-real)
target_link_libraries(screen-trace-real PRIVATE screen_trace_real_v1)

if(CHIPCAE_BUILD_TESTS)
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    add_executable(screen_trace_adapter_test tests/test_adapter.cpp)
    target_include_directories(screen_trace_adapter_test PRIVATE src)
    target_link_libraries(screen_trace_adapter_test PRIVATE screen_trace_real_v1)
    trace_warnings(screen_trace_adapter_test)
    add_test(NAME screen_trace_real
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/adapter_inputs.py"
                "$<TARGET_FILE:screen-trace-real>" "$<TARGET_FILE:screen_trace_adapter_test>")
    set_tests_properties(screen_trace_real PROPERTIES
        TIMEOUT 180 LABELS "screen;mesh;tierA;numerical")
endif()
