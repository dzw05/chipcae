cmake_minimum_required(VERSION 3.28)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(screen_coupling_ledger_acceptance LANGUAGES CXX)
endif()
set(SCREEN_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH "Source tree containing private jobmgr dependencies")
get_filename_component(SCREEN_REPO_ROOT "${SCREEN_REPO_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
if(NOT EXISTS "${SCREEN_REPO_ROOT}/jobmgr/src/sha256_stream.hpp")
    message(FATAL_ERROR "SCREEN_REPO_ROOT must provide jobmgr private spawner and streaming headers")
endif()
if(NOT TARGET jsoncons::jsoncons)
    find_package(jsoncons CONFIG QUIET)
    if(NOT TARGET jsoncons::jsoncons)
        find_package(jsoncons CONFIG REQUIRED PATHS "${SCREEN_REPO_ROOT}/desktop/third_party/jsoncons" NO_DEFAULT_PATH)
    endif()
endif()
if(NOT UNIX)
    message(FATAL_ERROR "screen ledger requires Linux or macOS POSIX durability")
endif()
add_library(screen_ledger verified_submission_v1.cpp ledger.cpp protocol.cpp canonical.cpp store.cpp evidence.cpp
    process.cpp publication.cpp history.cpp)
target_compile_features(screen_ledger PUBLIC cxx_std_20)
target_include_directories(screen_ledger PUBLIC "${CMAKE_CURRENT_LIST_DIR}"
    "${SCREEN_REPO_ROOT}/jobmgr/include" "${SCREEN_REPO_ROOT}/jobmgr/src")
target_link_libraries(screen_ledger PUBLIC jsoncons::jsoncons
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-pthread>)
if(APPLE)
    find_library(SCREEN_PROC_LIBRARY proc REQUIRED)
    target_link_libraries(screen_ledger PRIVATE "${SCREEN_PROC_LIBRARY}")
endif()
if(TARGET chipcae::jobmgr)
    target_link_libraries(screen_ledger PUBLIC chipcae::jobmgr)
else()
    target_sources(screen_ledger PRIVATE "${SCREEN_REPO_ROOT}/jobmgr/src/sha256.cpp"
        "${SCREEN_REPO_ROOT}/jobmgr/src/local_paths.cpp")
endif()
if(TARGET chipcae::jobmgr_local)
    target_link_libraries(screen_ledger PUBLIC chipcae::jobmgr_local)
else()
    target_sources(screen_ledger PRIVATE "${SCREEN_REPO_ROOT}/jobmgr/src/posix_spawner.cpp")
endif()
target_compile_options(screen_ledger PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
# Native consumers depend on this leaf; implementation dependencies stay private.
add_library(screen_verified_submission_v1 INTERFACE)
target_sources(screen_verified_submission_v1 INTERFACE
    FILE_SET HEADERS BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/verified_submission_v1.hpp")
target_compile_features(screen_verified_submission_v1 INTERFACE cxx_std_20)
target_link_libraries(screen_verified_submission_v1 INTERFACE
    "$<LINK_ONLY:screen_ledger>" jsoncons::jsoncons)

option(CHIPCAE_BUILD_TESTS "Build ledger acceptance tests" ON)
if(CHIPCAE_BUILD_TESTS)
    enable_testing()
    find_package(Python3 3 REQUIRED COMPONENTS Interpreter)
    add_executable(screen_ledger_test_executor tests/executor.cpp)
    target_link_libraries(screen_ledger_test_executor PRIVATE screen_ledger)
    target_compile_options(screen_ledger_test_executor PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_executable(screen_ledger_primitives tests/primitives.cpp)
    target_link_libraries(screen_ledger_primitives PRIVATE screen_ledger)
    target_compile_options(screen_ledger_primitives PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>)
    add_executable(screen_ledger_test_subject tests/subject.cpp)
    target_compile_definitions(screen_ledger_test_subject PRIVATE
        SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    add_dependencies(screen_ledger_test_subject screen_ledger_test_executor)
    target_compile_features(screen_ledger_test_subject PRIVATE cxx_std_20)
    target_link_libraries(screen_ledger_test_subject PRIVATE screen_ledger)
    target_compile_options(screen_ledger_test_subject PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Werror>
        $<$<CXX_COMPILER_ID:MSVC>:/W4;/WX>)
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/tests/expected-cases.txt" screen_cases)
    list(LENGTH screen_cases screen_case_count)
    # Each case may own one complete resource-lock window, plus process/readback overhead.
    math(EXPR screen_timeout "${screen_case_count} * (900 + 30) + 60")
    message(STATUS "screen_coupling_ledger: ${screen_case_count} cases; lock window 900s; per-case overhead 30s; TIMEOUT=${screen_timeout}s")
    add_test(NAME screen_coupling_ledger COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/acceptance.py"
        --subject $<TARGET_FILE:screen_ledger_test_subject>
        --output "${CMAKE_CURRENT_BINARY_DIR}/acceptance-evidence")
    set_tests_properties(screen_coupling_ledger PROPERTIES
        LABELS "screen;M6;tierA" TIMEOUT "${screen_timeout}"
        ENVIRONMENT "PYTHONDONTWRITEBYTECODE=1;OMP_NUM_THREADS=1;OPENBLAS_NUM_THREADS=1;PYTHONOPTIMIZE=")
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_iso tests/iso.cpp)
    target_link_libraries(screen_ledger_iso PRIVATE screen_ledger)
    target_compile_definitions(screen_ledger_iso PRIVATE
        SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    foreach(mode roundtrip forged tampered process_instance attempt_no native_bytes)
        add_test(NAME iso_${mode} COMMAND screen_ledger_iso ${mode})
        set_tests_properties(iso_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_iso_gaps tests/iso_gaps.cpp)
    target_link_libraries(screen_ledger_iso_gaps PRIVATE screen_ledger)
    target_compile_definitions(screen_ledger_iso_gaps PRIVATE
        SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    foreach(mode native_digest_inner pid_barrier_early pid_mismatch pid_barrier_ok reopen_replay reopen_superseded reopen_ok)
        add_test(NAME iso_${mode} COMMAND screen_ledger_iso_gaps ${mode})
        set_tests_properties(iso_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
endif()

if(CHIPCAE_BUILD_TESTS)
    foreach(suite lifecycle recovery_control)
        add_executable(screen_ledger_iso_${suite} tests/iso_${suite}.cpp tests/iso_control_noledger.cpp)
        target_link_libraries(screen_ledger_iso_${suite} PRIVATE screen_ledger)
        target_compile_definitions(screen_ledger_iso_${suite} PRIVATE
            SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
            SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    endforeach()
    foreach(mode life_superseded life_successor)
        add_test(NAME iso_${mode} COMMAND screen_ledger_iso_lifecycle ${mode})
        set_tests_properties(iso_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
    add_test(NAME iso_control_noledger_life_superseded COMMAND screen_ledger_iso_lifecycle life_superseded)
    foreach(mode reopen_replay reopen_superseded)
        add_test(NAME iso_control_noledger_${mode} COMMAND screen_ledger_iso_recovery_control ${mode})
        set_tests_properties(iso_control_noledger_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
    set_tests_properties(iso_control_noledger_life_superseded PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_iso_pid_instance tests/iso_pid_instance.cpp)
    target_link_libraries(screen_ledger_iso_pid_instance PRIVATE screen_ledger)
    target_compile_definitions(screen_ledger_iso_pid_instance PRIVATE
        SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    foreach(mode pid_reused pid_boot_changed pid_instance_ok)
        add_test(NAME iso_${mode} COMMAND screen_ledger_iso_pid_instance ${mode})
        set_tests_properties(iso_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_iso_claimed tests/iso_claimed.cpp tests/iso_control_noledger.cpp)
    target_link_libraries(screen_ledger_iso_claimed PRIVATE screen_ledger)
    target_compile_definitions(screen_ledger_iso_claimed PRIVATE
        SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    foreach(mode claimed_superseded claimed_ok)
        add_test(NAME iso_${mode} COMMAND screen_ledger_iso_claimed ${mode})
        set_tests_properties(iso_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_iso_start_contract tests/iso_start_contract.cpp)
    target_link_libraries(screen_ledger_iso_start_contract PRIVATE screen_ledger)
    target_compile_definitions(screen_ledger_iso_start_contract PRIVATE
        SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    foreach(mode start_channel_missing start_authorized_persisted start_authorized_ok start_channel_forged)
        add_test(NAME iso_${mode} COMMAND screen_ledger_iso_start_contract ${mode})
        set_tests_properties(iso_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
endif()

if(CHIPCAE_BUILD_TESTS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Mutation is an isolated build-directory copy; production has no test switch.
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/ledger.cpp" race_control_source)
    set(race_guard "    if (next.contains(\"attempt\") && next[\"attempt\"].contains(\"start_authorized\") &&")
    string(FIND "${race_control_source}" "${race_guard}" race_guard_begin)
    string(FIND "${race_control_source}" "    archive(next);" race_guard_end)
    if(race_guard_begin LESS 0 OR race_guard_end LESS race_guard_begin)
        message(FATAL_ERROR "race mutation guard not found")
    endif()
    string(SUBSTRING "${race_control_source}" 0 ${race_guard_begin} race_prefix)
    string(SUBSTRING "${race_control_source}" ${race_guard_end} -1 race_suffix)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/race_control_ledger.cpp" "${race_prefix}${race_suffix}")
    get_target_property(race_sources screen_ledger SOURCES)
    list(REMOVE_ITEM race_sources ledger.cpp)
    add_library(screen_ledger_race_control STATIC ${race_sources} "${CMAKE_CURRENT_BINARY_DIR}/race_control_ledger.cpp")
    target_compile_features(screen_ledger_race_control PUBLIC cxx_std_20)
    target_include_directories(screen_ledger_race_control PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${SCREEN_REPO_ROOT}/jobmgr/include" "${SCREEN_REPO_ROOT}/jobmgr/src")
    target_link_libraries(screen_ledger_race_control PUBLIC jsoncons::jsoncons -pthread)
    foreach(variant production control)
        add_executable(screen_ledger_claim_race_${variant} tests/iso_claim_race.cpp)
        if(variant STREQUAL "control")
            target_link_libraries(screen_ledger_claim_race_${variant} PRIVATE screen_ledger_race_control)
        else()
            target_link_libraries(screen_ledger_claim_race_${variant} PRIVATE screen_ledger)
        endif()
        target_compile_definitions(screen_ledger_claim_race_${variant} PRIVATE SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures" SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    endforeach()
    # Deliberately-red mutation control: not part of the formal candidate set.
    # Enable with -DSCREEN_LEDGER_RED_CONTROLS=ON and report it separately as red.
    option(SCREEN_LEDGER_RED_CONTROLS "Register deliberately-red mutation controls" OFF)
    if(SCREEN_LEDGER_RED_CONTROLS)
        add_test(NAME red_control_claim_race COMMAND screen_ledger_claim_race_control race)
        set_tests_properties(red_control_claim_race PROPERTIES LABELS "red_control" TIMEOUT 300)
    endif()
    add_test(NAME iso_claim_race COMMAND screen_ledger_claim_race_production race)
    foreach(mode early destructor try_lock)
        add_test(NAME iso_claim_${mode} COMMAND screen_ledger_claim_race_production ${mode})
    endforeach()
    set_tests_properties(iso_claim_race iso_claim_early iso_claim_destructor iso_claim_try_lock PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 300)
endif()

if(CHIPCAE_BUILD_TESTS)
    configure_file(tests/export_leaf.cmake.in export_leaf.cmake @ONLY)
    add_test(NAME iso_export_leaf_configure COMMAND cmake -P "${CMAKE_CURRENT_BINARY_DIR}/export_leaf.cmake")
    set_tests_properties(iso_export_leaf_configure PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 900)
endif()

if(CHIPCAE_BUILD_TESTS)
    set(SCREEN_READER_ROOT "" CACHE PATH "Read-only struct_thermal repository for native entry tests")
    if(SCREEN_READER_ROOT)
    find_package(Kokkos 4.3 REQUIRED)
    include("${SCREEN_READER_ROOT}/cmake/ChipcaeWarnings.cmake")
    add_library(screen_native_reader_model STATIC
        "${SCREEN_READER_ROOT}/solvers/struct_thermal/src/thermal.cpp"
        "${SCREEN_READER_ROOT}/solvers/struct_thermal/src/multigrid.cpp"
        "${SCREEN_READER_ROOT}/solvers/struct_thermal/src/audit.cpp")
    target_compile_features(screen_native_reader_model PUBLIC cxx_std_20)
    target_include_directories(screen_native_reader_model PUBLIC
        "${SCREEN_READER_ROOT}/solvers/struct_thermal/include"
        "${SCREEN_READER_ROOT}/core/include" "${SCREEN_READER_ROOT}/schema/include")
    target_link_libraries(screen_native_reader_model PUBLIC Kokkos::kokkos)
    add_executable(screen_ledger_iso_native_entry tests/iso_native_entry.cpp)
    target_link_libraries(screen_ledger_iso_native_entry PRIVATE screen_ledger screen_native_reader_model)
    target_compile_definitions(screen_ledger_iso_native_entry PRIVATE
        SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    target_compile_definitions(screen_ledger_iso_native_entry PRIVATE SCREEN_READER_SOURCE="${SCREEN_READER_ROOT}/solvers/struct_thermal/src/product.cpp")
    foreach(mode reader_ok byte_flip missing oversize legacy_hash kind_tampered)
        add_test(NAME iso_native_entry_${mode} COMMAND screen_ledger_iso_native_entry ${mode})
        set_tests_properties(iso_native_entry_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
    endif()
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_i25_registration tests/i25_registration.cpp)
    target_link_libraries(screen_ledger_i25_registration PRIVATE screen_ledger)
    target_compile_definitions(screen_ledger_i25_registration PRIVATE
        SCREEN_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        SCREEN_TEST_EXECUTOR="$<TARGET_FILE:screen_ledger_test_executor>")
    add_dependencies(screen_ledger_i25_registration screen_ledger_test_executor)
    foreach(mode cumulative replay wrong_preview intent rejected reopen)
        add_test(NAME i25_registration_${mode} COMMAND screen_ledger_i25_registration ${mode})
        set_tests_properties(i25_registration_${mode} PROPERTIES LABELS "screen;M6;tierA" TIMEOUT 60)
    endforeach()
endif()


# I25 gate 2: separate small screen-power/1 validator library (no Kokkos).
if(NOT TARGET screen_power_rules_v1)
    add_library(screen_power_rules_v1 STATIC "${SCREEN_REPO_ROOT}/solvers/fvm/screen/power_rules.cpp")
    target_include_directories(screen_power_rules_v1 PUBLIC "${SCREEN_REPO_ROOT}/solvers/fvm/screen")
    target_compile_features(screen_power_rules_v1 PUBLIC cxx_std_20)
    target_link_libraries(screen_power_rules_v1 PRIVATE jsoncons::jsoncons)
    target_compile_options(screen_power_rules_v1 PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_gates3 tests/gates3.cpp "${SCREEN_REPO_ROOT}/jobmgr/src/screen_adapters.cpp")
    target_include_directories(screen_ledger_gates3 PRIVATE "${SCREEN_REPO_ROOT}/apps/chipcae-screen/native/include")
    target_link_libraries(screen_ledger_gates3 PRIVATE screen_ledger screen_power_rules_v1)
    target_compile_options(screen_ledger_gates3 PRIVATE -Wall -Wextra -Wpedantic -Werror)
    foreach(mode valid mismatch symlink oversize unconfigured invalid fifo)
        add_test(NAME gates3_${mode} COMMAND screen_ledger_gates3 ${mode})
        set_tests_properties(gates3_${mode} PROPERTIES LABELS "screen;tierA" TIMEOUT 60)
    endforeach()
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_gate1 tests/gate1.cpp "${SCREEN_REPO_ROOT}/jobmgr/src/screen_adapters.cpp")
    target_include_directories(screen_ledger_gate1 PRIVATE "${SCREEN_REPO_ROOT}/apps/chipcae-screen/native/include")
    target_link_libraries(screen_ledger_gate1 PRIVATE screen_ledger screen_power_rules_v1)
    target_compile_options(screen_ledger_gate1 PRIVATE -Wall -Wextra -Wpedantic -Werror)
    foreach(mode hmm_closed unknown_closed struct_unsigned)
        add_test(NAME gate1_${mode} COMMAND screen_ledger_gate1 ${mode})
        set_tests_properties(gate1_${mode} PROPERTIES LABELS "screen;tierA" TIMEOUT 60)
    endforeach()
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(screen_ledger_gate2 tests/gate2.cpp "${SCREEN_REPO_ROOT}/jobmgr/src/screen_adapters.cpp")
    target_include_directories(screen_ledger_gate2 PRIVATE "${SCREEN_REPO_ROOT}/apps/chipcae-screen/native/include")
    target_link_libraries(screen_ledger_gate2 PRIVATE screen_ledger screen_power_rules_v1)
    target_compile_options(screen_ledger_gate2 PRIVATE -Wall -Wextra -Wpedantic -Werror)
    foreach(mode wrong_lock bad_case missing_lock)
        add_test(NAME gate2_${mode} COMMAND screen_ledger_gate2 ${mode})
        set_tests_properties(gate2_${mode} PROPERTIES LABELS "screen;tierA" TIMEOUT 60)
    endforeach()
endif()
