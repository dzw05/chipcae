cmake_minimum_required(VERSION 3.20)
project(ScreenFieldReaderAcceptance LANGUAGES C CXX)
option(CHIPCAE_BUILD_TESTS "Build reader acceptance" ON)
option(CHIPCAE_WARNINGS_AS_ERRORS "Treat warnings as errors" ON)
set(CHIPCAE_SDK_PREFIX "$ENV{CHIPCAE_SDK_PREFIX}" CACHE PATH "Desktop dependency prefix")
if(CHIPCAE_SDK_PREFIX)
    list(PREPEND CMAKE_PREFIX_PATH "${CHIPCAE_SDK_PREFIX}")
endif()
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets)
find_package(VTK REQUIRED COMPONENTS CommonCore CommonDataModel IOHDF)
find_package(HDF5 REQUIRED COMPONENTS C)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import h5py, numpy"
    RESULT_VARIABLE fixture_dependencies)
if(NOT fixture_dependencies EQUAL 0)
    message(FATAL_ERROR "Reader fixtures require Python h5py and numpy")
endif()
# Reuse the integrated results target, or compile the unchanged repository IO sources.
set(CHIPCAE_REPOSITORY_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Repository supplying legacy ResultSession")
if(NOT TARGET chipcae_desktop_results)
    foreach(required desktop/io/ResultSession.cpp io/src/event_log.cpp)
        if(NOT EXISTS "${CHIPCAE_REPOSITORY_ROOT}/${required}")
            message(FATAL_ERROR "Missing ResultSession dependency: ${required}")
        endif()
    endforeach()
    add_library(screen_reader_results STATIC
        "${CHIPCAE_REPOSITORY_ROOT}/desktop/io/ResultSession.cpp"
        "${CHIPCAE_REPOSITORY_ROOT}/io/src/event_log.cpp")
    target_compile_features(screen_reader_results PUBLIC cxx_std_20)
    target_include_directories(screen_reader_results PUBLIC
        "${CHIPCAE_REPOSITORY_ROOT}/desktop/io" "${CHIPCAE_REPOSITORY_ROOT}/io/include")
    target_link_libraries(screen_reader_results PUBLIC Qt6::Core VTK::CommonDataModel
        VTK::IOHDF PRIVATE VTK::hdf5)
    set(reader_results_target screen_reader_results)
else()
    set(reader_results_target chipcae_desktop_results)
endif()
add_library(screen_field_reader STATIC src/Reader.cpp src/SelectionModel.cpp
    src/ReaderWidget.cpp src/ResultSessionAdapter.cpp)
target_compile_features(screen_field_reader PUBLIC cxx_std_20)
target_include_directories(screen_field_reader PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(screen_field_reader PUBLIC Qt6::Widgets VTK::CommonCore PRIVATE HDF5::HDF5 ${reader_results_target})
target_compile_options(screen_field_reader PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
    $<$<AND:$<BOOL:${CHIPCAE_WARNINGS_AS_ERRORS}>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-Werror>)
if(CHIPCAE_BUILD_TESTS)
    enable_testing()
    add_executable(screen_reader_vtk_snapshot tests/vtk_snapshot_tests.cpp)
    target_link_libraries(screen_reader_vtk_snapshot PRIVATE screen_field_reader VTK::CommonDataModel)
    target_compile_options(screen_reader_vtk_snapshot PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
        $<$<AND:$<BOOL:${CHIPCAE_WARNINGS_AS_ERRORS}>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-Werror>)
    add_test(NAME screen_field_reader COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_vtk_snapshot.py"
        --fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        --reader "$<TARGET_FILE:screen_reader_vtk_snapshot>")
    set_tests_properties(screen_field_reader PROPERTIES TIMEOUT 60 LABELS "screen;M7;tierA")
    add_executable(screen_reader_acceptance tests/reader_tests.cpp)
    target_link_libraries(screen_reader_acceptance PRIVATE screen_field_reader
        HDF5::HDF5 VTK::CommonDataModel VTK::IOHDF)
    target_compile_options(screen_reader_acceptance PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>
        $<$<AND:$<BOOL:${CHIPCAE_WARNINGS_AS_ERRORS}>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-Werror>
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<AND:$<BOOL:${CHIPCAE_WARNINGS_AS_ERRORS}>,$<CXX_COMPILER_ID:MSVC>>:/WX>)
    add_test(NAME screen_reader_harness_error COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_harness_error.py")
    set_tests_properties(screen_reader_harness_error PROPERTIES TIMEOUT 30 LABELS "screen;M7;tierA")
    add_test(NAME screen_desktop_reader COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_acceptance.py"
        --fixtures "${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
        --output "${CMAKE_CURRENT_BINARY_DIR}/reader-output"
        --reader "$<TARGET_FILE:screen_reader_acceptance>")
    set_tests_properties(screen_desktop_reader PROPERTIES TIMEOUT 300
        LABELS "screen;M7;tierA" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
