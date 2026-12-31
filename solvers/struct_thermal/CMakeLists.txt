cmake_minimum_required(VERSION 3.22)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(chipcae_struct_thermal LANGUAGES CXX)
    find_package(Kokkos 4.3 REQUIRED)
    include(../../cmake/ChipcaeWarnings.cmake)
    option(CHIPCAE_BUILD_TESTS "Build solver tests" ON)
    if(CHIPCAE_BUILD_TESTS)
        enable_testing()
    endif()
endif()

add_library(chipcae_struct_thermal src/thermal.cpp src/multigrid.cpp src/audit.cpp src/assembly.cpp src/native_adapter.cpp)
add_library(chipcae::struct_thermal ALIAS chipcae_struct_thermal)
target_compile_features(chipcae_struct_thermal PUBLIC cxx_std_20)
target_link_libraries(chipcae_struct_thermal PUBLIC Kokkos::kokkos)
target_include_directories(chipcae_struct_thermal PUBLIC include ../../schema/include ../../core/include)
target_include_directories(chipcae_struct_thermal PRIVATE ../../desktop/third_party/jsoncons/include)
chipcae_set_warnings(chipcae_struct_thermal)

add_executable(struct_thermal_bench src/bench.cpp)
target_link_libraries(struct_thermal_bench PRIVATE chipcae::struct_thermal)
chipcae_set_warnings(struct_thermal_bench)

add_executable(struct_thermal src/product.cpp)
target_link_libraries(struct_thermal PRIVATE chipcae::struct_thermal)
chipcae_set_warnings(struct_thermal)

if(CHIPCAE_BUILD_TESTS)
    function(struct_test name target)
        add_test(NAME struct_thermal_${name} COMMAND ${target} ${ARGN})
        set_tests_properties(struct_thermal_${name} PROPERTIES
            LABELS "struct_thermal;numerical;module;owner:M3" TIMEOUT 120
            ENVIRONMENT "OPENBLAS_NUM_THREADS=1;OMP_NUM_THREADS=1;OMP_PROC_BIND=false")
    endfunction()
    foreach(name operators limits mapping robin_once rejections rb1 assemble_defaults review_0d112d81)
        add_executable(test_struct_${name} tests/${name}.cpp)
        target_link_libraries(test_struct_${name} PRIVATE chipcae::struct_thermal)
        chipcae_set_warnings(test_struct_${name})
        if(name STREQUAL "rejections")
            struct_test(${name} test_struct_${name} $<TARGET_FILE:struct_thermal>)
        else()
            struct_test(${name} test_struct_${name})
        endif()
    endforeach()
    set(CHIPCAE_TRACE_MAPPING_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH
        "Source tree containing mesh/background/include/chipcae/mesh/background/trace_mapping.hpp")
    set(trace_include "${CHIPCAE_TRACE_MAPPING_ROOT}/mesh/background/include")
    if(EXISTS "${trace_include}/chipcae/mesh/background/trace_mapping.hpp")
        add_executable(test_struct_trace tests/trace_mapping.cpp)
        target_include_directories(test_struct_trace PRIVATE "${trace_include}")
        target_link_libraries(test_struct_trace PRIVATE chipcae::struct_thermal)
        chipcae_set_warnings(test_struct_trace)
        struct_test(trace_mapping test_struct_trace)
    else()
        struct_test(trace_mapping cmake -E echo
            "SKIP: trace_mapping.hpp unavailable. Set CHIPCAE_TRACE_MAPPING_ROOT")
        set_tests_properties(struct_thermal_trace_mapping PROPERTIES SKIP_REGULAR_EXPRESSION "SKIP:")
    endif()
    add_executable(test_struct_thermal tests/test_thermal.cpp)
    target_link_libraries(test_struct_thermal PRIVATE chipcae::struct_thermal)
    chipcae_set_warnings(test_struct_thermal)
    foreach(name sources invalid layered affine mms contrast anisotropy aspect blocks replay)
        struct_test(${name} test_struct_thermal ${name})
    endforeach()
    if(TARGET chipcae_fvm AND CHIPCAE_ENABLE_MFEM AND MFEM_USE_PETSC)
        add_executable(test_struct_hmm tests/test_hmm.cpp)
        # Enable the existing session guard even in REQUIRE_KOKKOS-only builds.
        target_compile_definitions(test_struct_hmm PRIVATE CHIPCAE_ENABLE_KOKKOS=1)
        target_include_directories(test_struct_hmm PRIVATE ../fvm/tests ../fvm/src)
        target_link_libraries(test_struct_hmm PRIVATE chipcae::struct_thermal chipcae::fvm)
        chipcae_set_warnings(test_struct_hmm)
        struct_test(hmm test_struct_hmm)
    endif()
    struct_test(reproducible cmake -Dsolver=$<TARGET_FILE:struct_thermal_bench>
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/reproduce.cmake")
    struct_test(modes cmake -Dsolver=$<TARGET_FILE:struct_thermal_bench>
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/repro_modes.cmake")
    add_executable(struct_thermal_native_v2_surface_rhs tests/native_v2_surface_rhs.cpp)
    target_link_libraries(struct_thermal_native_v2_surface_rhs PRIVATE chipcae::struct_thermal)
    chipcae_set_warnings(struct_thermal_native_v2_surface_rhs)
    struct_test(native_v2_surface_rhs struct_thermal_native_v2_surface_rhs)
    add_executable(struct_thermal_native_v2_srcgeom tests/native_v2_srcgeom.cpp)
    target_link_libraries(struct_thermal_native_v2_srcgeom PRIVATE chipcae::struct_thermal)
    chipcae_set_warnings(struct_thermal_native_v2_srcgeom)
    foreach(case moved power remap missing codec legacy mixed gating)
        struct_test(native_v2_srcgeom_${case} struct_thermal_native_v2_srcgeom ${case}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        set_tests_properties(struct_thermal_native_v2_srcgeom_${case} PROPERTIES RUN_SERIAL TRUE)
    endforeach()
    add_executable(struct_thermal_native_v2_envelope tests/native_v2_envelope.cpp)
    target_link_libraries(struct_thermal_native_v2_envelope PRIVATE chipcae::struct_thermal)
    chipcae_set_warnings(struct_thermal_native_v2_envelope)
    struct_test(native_v2_envelope struct_thermal_native_v2_envelope all
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    struct_test(native_v2_envelope_legacy struct_thermal_native_v2_envelope legacy
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    struct_test(native_v2_envelope_xmin_change_not_power struct_thermal_native_v2_envelope xmin)
    struct_test(native_v2_envelope_same_bc_id_power_only struct_thermal_native_v2_envelope power)
    add_executable(struct_thermal_native_v2_explicit6 tests/native_v2_explicit6.cpp)
    target_link_libraries(struct_thermal_native_v2_explicit6 PRIVATE chipcae::struct_thermal)
    chipcae_set_warnings(struct_thermal_native_v2_explicit6)
    struct_test(native_v2_explicit6 struct_thermal_native_v2_explicit6)
    struct_test(native_v2_explicit6_entry struct_thermal_native_v2_explicit6 entry)
    set(CHIPCAE_RB1_STABLE_IDS_FILE "" CACHE FILEPATH "Signed RB1 stable ID inventory")
    set(CHIPCAE_RB1_NATIVE_FILE "" CACHE FILEPATH "External RB1 native input (Reader only)")
    set(CHIPCAE_RB1_NATIVE_SHA256 "" CACHE STRING "External RB1 native input SHA256")
    if(CHIPCAE_RB1_STABLE_IDS_FILE OR CHIPCAE_RB1_NATIVE_FILE OR CHIPCAE_RB1_NATIVE_SHA256)
        if(NOT CHIPCAE_RB1_STABLE_IDS_FILE OR NOT CHIPCAE_RB1_NATIVE_FILE OR
           NOT CHIPCAE_RB1_NATIVE_SHA256)
            message(FATAL_ERROR "RB1 signed configuration requires inventory, native input and SHA256")
        endif()
    endif()
    if(CHIPCAE_RB1_STABLE_IDS_FILE)
        file(SHA256 "${CHIPCAE_RB1_STABLE_IDS_FILE}" rb1_ids_sha)
        if(NOT rb1_ids_sha STREQUAL "b8b360e3a06f15ce86fa48cdc8a0811b0321e2c0eaf4c81b5abcf583f920c6b1")
            message(FATAL_ERROR "RB1 stable ID inventory SHA256 mismatch")
        endif()
        set(rb1_inventory "${CHIPCAE_RB1_STABLE_IDS_FILE}")
    else()
        set(rb1_inventory "${CMAKE_CURRENT_BINARY_DIR}/rb1-stable-ids.md")
        file(WRITE "${rb1_inventory}" "")
    endif()
    if(CHIPCAE_RB1_NATIVE_FILE)
        if(NOT CHIPCAE_RB1_NATIVE_SHA256 STREQUAL "c8fc0a59dc6aa52892cfe901ef378963685530b0c1e6c5edd41b9797b92a4f65")
            message(FATAL_ERROR "RB1 native SHA256 missing or incorrect")
        endif()
        file(SHA256 "${CHIPCAE_RB1_NATIVE_FILE}" rb1_native_sha)
        if(NOT rb1_native_sha STREQUAL CHIPCAE_RB1_NATIVE_SHA256)
            message(FATAL_ERROR "RB1 native input SHA256 mismatch")
        endif()
    endif()
    target_compile_definitions(struct_thermal_native_v2_explicit6 PRIVATE
        RB1_STABLE_IDS_FILE="${rb1_inventory}"
        RB1_NATIVE_FILE="${CHIPCAE_RB1_NATIVE_FILE}")
    if(CHIPCAE_RB1_STABLE_IDS_FILE)
        struct_test(native_v2_RB1_source_ID_PENDING struct_thermal_native_v2_explicit6 PENDING)
    else()
        struct_test(native_v2_RB1_source_ID_PENDING_unsigned_rejected ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:struct_thermal_native_v2_explicit6> -DMODE=PENDING
            -DEXPECT_EXACT=ON
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/rb1_expect_fail.cmake)
        # #598 native_v2_RB1_inventory_missing kept under #608 PENDING semantics (merge candidate).
        struct_test(native_v2_RB1_inventory_missing ${CMAKE_COMMAND}
            -Dprogram=$<TARGET_FILE:struct_thermal_native_v2_explicit6>
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/rb1_inventory_missing.cmake")
        set_tests_properties(struct_thermal_native_v2_RB1_inventory_missing PROPERTIES
            PASS_REGULAR_EXPRESSION "^-- signed RB1 inventory missing\n$")
    endif()
    struct_test(native_v2_RB1_PENDING_empty_arg_rejected ${CMAKE_COMMAND}
        -DEXE=$<TARGET_FILE:struct_thermal_native_v2_explicit6> -DMODE=PENDING -DINV=
        "-DEXPECT=PENDING: extra arguments rejected"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/rb1_expect_fail.cmake)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb1-stable-ids-empty.md" "")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/rb1-stable-ids-forged.md"
        "| 稳定 die ID | host_si |\n| 显式源 ID | host_si.src.-z.1 |\n")
    # Each case must exit exactly 1 and print the expected reason (tests/rb1_expect_fail.cmake).
    foreach(case
            "missing_inventory_reason|PENDING_REASON|rb1-stable-ids-empty.md|inventory missing .empty. set CHIPCAE_RB1_STABLE_IDS_FILE"
            "forged_inventory_reason_rejected|PENDING_REASON|rb1-stable-ids-forged.md|only a 0-byte inventory is accepted"
            "forged_inventory_pending_rejected|PENDING|rb1-stable-ids-forged.md|PENDING: extra arguments rejected")
        string(REPLACE "|" ";" parts "${case}")
        list(GET parts 0 case_name)
        list(GET parts 1 case_mode)
        list(GET parts 2 case_file)
        list(GET parts 3 case_expect)
        struct_test(native_v2_RB1_${case_name} ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:struct_thermal_native_v2_explicit6> -DMODE=${case_mode}
            -DINV=${CMAKE_CURRENT_BINARY_DIR}/${case_file} -DEXPECT=${case_expect}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/rb1_expect_fail.cmake)
    endforeach()
    add_executable(struct_thermal_native_v2_parse tests/native_v2_parse.cpp)
    target_link_libraries(struct_thermal_native_v2_parse PRIVATE chipcae::struct_thermal)
    chipcae_set_warnings(struct_thermal_native_v2_parse)
    struct_test(native_v2_parse struct_thermal_native_v2_parse)
    add_executable(struct_thermal_native_v2_legacy_fixture tests/native_v2_legacy_fixture.cpp)
    target_link_libraries(struct_thermal_native_v2_legacy_fixture PRIVATE chipcae::struct_thermal)
    chipcae_set_warnings(struct_thermal_native_v2_legacy_fixture)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        struct_test(native_v2_srcgeom_cli "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_v2_srcgeom_cli.py"
            $<TARGET_FILE:struct_thermal> "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
        struct_test(native_v2_legacy_fixture "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_v2_legacy_fixture.py"
            $<TARGET_FILE:struct_thermal_native_v2_legacy_fixture>
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/native-three-cell.input.native"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/native-three-cell.v2.input.native")
        add_executable(test_struct_product_mem_reader tests/product_mem_reader.cpp)
        target_link_libraries(test_struct_product_mem_reader PRIVATE chipcae::struct_thermal)
        chipcae_set_warnings(test_struct_product_mem_reader)
        struct_test(product_mem_reader "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/product_mem_reader.py"
            $<TARGET_FILE:test_struct_product_mem_reader>)
        struct_test(timing "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/timing.py"
            $<TARGET_FILE:struct_thermal_bench>)
        struct_test(product "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/product.py"
                    $<TARGET_FILE:struct_thermal>)
        struct_test(cross_operators "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/compare_operators.py" $<TARGET_FILE:struct_thermal_bench>)
    else()
        message(WARNING "Python3 interpreter missing: product and cross-operator tests unavailable")
    endif()
    struct_test(high_power struct_thermal_bench 200 200 1 high-power.bin stencil --power-W 100)
    set_tests_properties(struct_thermal_high_power PROPERTIES
        PASS_REGULAR_EXPRESSION "input_W=100 ")
    find_program(GNU_TIME NAMES gtime time)
    find_program(BASH_PROGRAM bash)
    if(GNU_TIME AND BASH_PROGRAM AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        struct_test(invalid_rss cmake -Dtimer=${GNU_TIME} -Dbash=${BASH_PROGRAM}
            -Dcli=$<TARGET_FILE:struct_thermal> -Dbench=$<TARGET_FILE:struct_thermal_bench>
            -Dlimits=$<TARGET_FILE:test_struct_limits>
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid_rss.cmake")
        set_tests_properties(struct_thermal_invalid_rss PROPERTIES TIMEOUT 30)
    else()
        struct_test(invalid_rss cmake -E echo "SKIP: Linux, GNU time and bash required")
        set_tests_properties(struct_thermal_invalid_rss PROPERTIES SKIP_REGULAR_EXPRESSION "SKIP:")
    endif()
    option(CHIPCAE_STRUCT_THERMAL_BENCHMARKS "Run full-process GNU time measurements" OFF)
    if(CHIPCAE_STRUCT_THERMAL_BENCHMARKS)
        find_program(GNU_TIME NAMES gtime time REQUIRED)
        function(measure nx ny threads splits mode)
            set(tag "${nx}x${ny}_t${threads}_b${splits}")
            if(NOT mode STREQUAL "stencil")
                string(APPEND tag "_${mode}")
            endif()
            add_test(NAME struct_bench_${tag}
                COMMAND "${GNU_TIME}" -v -o "${tag}.time" $<TARGET_FILE:struct_thermal_bench>
                        ${nx} ${ny} ${splits} "${tag}.bin" ${mode})
            set_tests_properties(struct_bench_${tag} PROPERTIES LABELS "struct_bench;perf;owner:M3"
                TIMEOUT 300 RUN_SERIAL TRUE
                ENVIRONMENT "LC_ALL=C;OMP_PROC_BIND=false;OMP_NUM_THREADS=${threads}")
            if(nx EQUAL 200 AND splits EQUAL 1)
                set_tests_properties(struct_bench_${tag} PROPERTIES FIXTURES_SETUP struct_million)
            endif()
            if(threads EQUAL 4 AND splits EQUAL 1)
                set_property(TEST struct_bench_${tag} APPEND PROPERTY FIXTURES_SETUP "${nx}x${ny}")
            endif()
        endfunction()
        foreach(mode stencil sparse matrix-free)
            foreach(threads 1 2 4)
                measure(200 200 ${threads} 1 ${mode})
            endforeach()
            measure(400 250 4 1 ${mode})
        endforeach()
        measure(200 200 4 2 stencil)
        add_test(NAME struct_bench_check COMMAND cmake
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/bench_check.cmake")
        set_tests_properties(struct_bench_check PROPERTIES LABELS "struct_bench;perf;owner:M3"
            FIXTURES_REQUIRED struct_million TIMEOUT 120)
        add_test(NAME struct_bench_ten_million COMMAND struct_thermal_bench
                 800 500 1 ten-million.bin stencil --max-cells 10000000)
        set_tests_properties(struct_bench_ten_million PROPERTIES LABELS "struct_bench;perf;owner:M3"
            TIMEOUT 600 RUN_SERIAL TRUE ENVIRONMENT "OMP_PROC_BIND=false;OMP_NUM_THREADS=4")
        if(Python3_Interpreter_FOUND)
            foreach(size 200x200 400x250)
                set(tag "${size}_t4_b1")
                add_test(NAME struct_bench_compare_${size} COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/compare_operators.py"
                    "${tag}.bin" "${tag}_sparse.bin" "${tag}_matrix-free.bin")
                set_tests_properties(struct_bench_compare_${size} PROPERTIES
                    LABELS "struct_bench;perf;owner:M3" TIMEOUT 120 FIXTURES_REQUIRED "${size}")
            endforeach()
        endif()
    endif()
endif()

option(CHIPCAE_ENABLE_TRACE_READER "Build exported trace evidence reader" ON)
if(CHIPCAE_ENABLE_TRACE_READER)
    if(NOT TARGET chipcae_trace_reader)
        find_package(jsoncons QUIET)
        if(jsoncons_FOUND)
            add_subdirectory(../../coupling/trace_reader trace_reader)
        endif()
    endif()
    if(CHIPCAE_BUILD_TESTS AND TARGET chipcae_trace_reader)
        add_executable(test_trace_reader tests/trace_reader.cpp)
        target_link_libraries(test_trace_reader PRIVATE chipcae::trace_reader chipcae::struct_thermal jsoncons)
        chipcae_set_warnings(test_trace_reader)
        struct_test(trace_reader test_trace_reader)
    endif()
endif()
