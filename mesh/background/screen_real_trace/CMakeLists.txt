cmake_minimum_required(VERSION 3.20)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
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
    # Keep unrelated repository tests out of the standalone leaf registry.
    set(CHIPCAE_BUILD_TESTS OFF)
    include("${PROJECT_SOURCE_DIR}/cmake/ChipcaeWarnings.cmake")
    include("${PROJECT_SOURCE_DIR}/cmake/ChipcaeDependencies.cmake")
    foreach(_dir IN ITEMS core geometry geometry/ecad mesh/background)
        add_subdirectory("${PROJECT_SOURCE_DIR}/${_dir}" "deps/${_dir}" EXCLUDE_FROM_ALL)
    endforeach()
endfunction()

set(_trace_source_cache "")
# Internal dependencies come from the reviewed repository sources.
if(NOT TARGET chipcae_mesh_background)
    if(NOT EXISTS "${CHIPCAE_TRACE_ROOT}/mesh/background/src/trace_mapping.cpp")
        message(FATAL_ERROR "Missing reviewed map_traces source in CHIPCAE_TRACE_ROOT")
    endif()
    if(NOT CMAKE_C_COMPILER_LOADED)
        enable_language(C)
    endif()
    if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
        # Offline builders select dependency sources from CMakeCache.txt.
        option(CHIPCAE_ENABLE_ECAD "Import original ECAD artwork" ON)
        option(CHIPCAE_ENABLE_JSONCONS "Read trace manifests and stacks" ON)
        set(_trace_source_cache "${CMAKE_BINARY_DIR}/CMakeCache.txt")
    else()
        # Keep these defaults local when a parent delegates the source build.
        foreach(_feature IN ITEMS CHIPCAE_ENABLE_ECAD CHIPCAE_ENABLE_JSONCONS)
            if(NOT DEFINED ${_feature})
                set(${_feature} ON)
            endif()
        endforeach()
    endif()
    if(NOT CHIPCAE_ENABLE_ECAD OR NOT CHIPCAE_ENABLE_JSONCONS)
        message(FATAL_ERROR "screen-trace-real requires CHIPCAE_ENABLE_ECAD and CHIPCAE_ENABLE_JSONCONS")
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

if(NOT TARGET chipcae_struct_thermal)
    find_package(Kokkos 4.3 REQUIRED)
    set(_saved_tests "${CHIPCAE_BUILD_TESTS}")
    set(CHIPCAE_BUILD_TESTS OFF)
    add_subdirectory("${_root}/solvers/struct_thermal" "deps/struct_thermal" EXCLUDE_FROM_ALL)
    set(CHIPCAE_BUILD_TESTS "${_saved_tests}")
endif()

if(NOT TARGET screen_material_connections)
    set(_contacts_tests "${CHIPCAE_BUILD_TESTS}")
    set(CHIPCAE_BUILD_TESTS OFF)
    add_subdirectory("${_root}/material/screen_connections" "deps/screen_connections")
    set(CHIPCAE_BUILD_TESTS "${_contacts_tests}")
endif()

add_library(screen_trace_real_v1 STATIC
    src/manifest.cpp src/ecad_adapter.cpp src/trace_adapter.cpp src/evidence.cpp)
trace_warnings(screen_trace_real_v1)
target_include_directories(screen_trace_real_v1 PUBLIC include
    PRIVATE "${CHIPCAE_TRACE_INCLUDE}" "${CHIPCAE_TRACE_IO_INCLUDE}")
target_compile_definitions(screen_trace_real_v1 PRIVATE
    SCREEN_TRACE_STACK_SCHEMA="${CHIPCAE_TRACE_STACK_SCHEMA}")
target_link_libraries(screen_trace_real_v1 PUBLIC chipcae_stack jsoncons chipcae_mesh_background
    PRIVATE chipcae::geometry_ecad chipcae::struct_thermal
            screen_material_connections Clipper2)
add_executable(screen-trace-real src/main.cpp)
trace_warnings(screen-trace-real)
target_link_libraries(screen-trace-real PRIVATE screen_trace_real_v1)

add_executable(screen-trace-native src/main.cpp)
trace_warnings(screen-trace-native)
target_compile_definitions(screen-trace-native PRIVATE SCREEN_TRACE_NATIVE=1)
target_link_libraries(screen-trace-native PRIVATE screen_trace_real_v1)

add_executable(screen-trace-inventory src/inventory.cpp)
trace_warnings(screen-trace-inventory)
target_link_libraries(screen-trace-inventory PRIVATE chipcae::geometry_ecad)

if(CHIPCAE_BUILD_TESTS)
    find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
    configure_file(tests/benchmark.py.in screen-trace-bench @ONLY
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE)
    add_executable(screen_trace_adapter_test tests/test_adapter.cpp)
    target_include_directories(screen_trace_adapter_test PRIVATE src)
    target_link_libraries(screen_trace_adapter_test PRIVATE screen_trace_real_v1)
    trace_warnings(screen_trace_adapter_test)
    add_test(NAME screen_trace_real
        COMMAND Python3::Interpreter -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/adapter_inputs.py"
                "$<TARGET_FILE:screen-trace-real>" "$<TARGET_FILE:screen_trace_adapter_test>"
                "${CMAKE_CURRENT_BINARY_DIR}/mapper-$<CONFIG>.txt" ${_trace_source_cache})
    set_tests_properties(screen_trace_real PROPERTIES
        TIMEOUT 180 LABELS "screen;mesh;tierA;numerical")
endif()

if(CHIPCAE_BUILD_TESTS)
    add_subdirectory(tests/connections)
    add_executable(screen_import_contacts_test "${_root}/material/screen_connections/tests/import_contacts.cpp")
    target_link_libraries(screen_import_contacts_test PRIVATE screen_trace_real_v1)
    trace_warnings(screen_import_contacts_test)
    add_test(NAME screen_import_contacts COMMAND screen_import_contacts_test)
    set_tests_properties(screen_import_contacts PROPERTIES TIMEOUT 120 LABELS "screen;material;tierA;numerical")
endif()
if(CHIPCAE_BUILD_TESTS)
    add_test(NAME screen_trace_native_order COMMAND Python3::Interpreter -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/native_order.py
        $<TARGET_FILE:screen-trace-real> $<TARGET_FILE:screen-trace-native>
        $<TARGET_FILE:screen-trace-inventory>)
    set_tests_properties(screen_trace_native_order PROPERTIES TIMEOUT 180 LABELS "screen;mesh;tierA")
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_trace_mapped_pipeline_test tests/mapped_pipeline.cpp)
    target_include_directories(screen_trace_mapped_pipeline_test PRIVATE src)
    target_link_libraries(screen_trace_mapped_pipeline_test PRIVATE screen_trace_real_v1
        chipcae::struct_thermal)
    trace_warnings(screen_trace_mapped_pipeline_test)
    add_test(NAME screen_trace_mapped_pipeline COMMAND ${CMAKE_COMMAND}
        -Dtest=$<TARGET_FILE:screen_trace_mapped_pipeline_test>
        -Dnative=$<TARGET_FILE:screen-trace-native>
        -Dsolver=$<TARGET_FILE:struct_thermal_mapped>
        -Dfixture=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/mapped
        -Dscratch=${CMAKE_CURRENT_BINARY_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/mapped_pipeline.cmake)
    set_tests_properties(screen_trace_mapped_pipeline PROPERTIES TIMEOUT 180
        LABELS "screen;mesh;tierA;numerical" ENVIRONMENT "OMP_NUM_THREADS=1;OMP_PROC_BIND=false")
endif()

if(CHIPCAE_BUILD_TESTS AND NOT TARGET test_trace_attribution)
    foreach(_test IN ITEMS attribution mapping analysis ecad)
        add_executable(test_trace_${_test} "${_root}/mesh/background/tests/trace_${_test}.cpp")
        target_link_libraries(test_trace_${_test} PRIVATE chipcae_mesh_background chipcae_stack chipcae::geometry_ecad)
        trace_warnings(test_trace_${_test})
    endforeach()
    add_test(NAME trace_mapping_attribution COMMAND test_trace_attribution)
    add_test(NAME trace_mapping_ecad COMMAND test_trace_ecad "${CHIPCAE_TRACE_STACK_SCHEMA}")
    foreach(_case IN ITEMS fractions connectivity direction reference million snap_xy snap_z shared_edges collinear_z collinear_xy channel_floor)
        add_test(NAME trace_mapping_${_case} COMMAND test_trace_mapping ${_case})
        set_tests_properties(trace_mapping_${_case} PROPERTIES TIMEOUT 120 LABELS "trace_mapping_v1;mesh;tierA;numerical")
    endforeach()
    foreach(_case IN ITEMS gaps oblique exchange)
        add_test(NAME trace_mapping_${_case} COMMAND test_trace_analysis ${_case})
        set_tests_properties(trace_mapping_${_case} PROPERTIES TIMEOUT 120 LABELS "trace_mapping_v1;mesh;tierA;numerical")
    endforeach()
    set_tests_properties(trace_mapping_attribution trace_mapping_ecad PROPERTIES TIMEOUT 120 LABELS "trace_mapping_v1;mesh;tierA;numerical")
endif()
