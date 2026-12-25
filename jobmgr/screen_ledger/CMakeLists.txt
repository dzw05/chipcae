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
