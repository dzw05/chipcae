# Standalone HDF5 1.10 variant of the reader acceptance (Dot t3832u, option A).
# Reuses the unchanged reader sources and the original acceptance driver and harness.
# It never finds or links VTK, so only one HDF5 (the one under HDF5_ROOT) can be loaded.
# Not added to the parent project: the original screen_desktop_reader is unchanged.
cmake_minimum_required(VERSION 3.20)
project(ScreenFieldReaderHdf5110 LANGUAGES C CXX)
enable_testing()
set(CHIPCAE_SDK_PREFIX "$ENV{CHIPCAE_SDK_PREFIX}" CACHE PATH "Desktop dependency prefix (Qt only here)")
if(CHIPCAE_SDK_PREFIX)
    list(PREPEND CMAKE_PREFIX_PATH "${CHIPCAE_SDK_PREFIX}")
endif()
if(NOT HDF5_ROOT)
    message(FATAL_ERROR "HDF5_ROOT must point at an installed HDF5 1.10 (no default search)")
endif()
cmake_policy(SET CMP0074 NEW)
set(HDF5_NO_FIND_PACKAGE_CONFIG_FILE ON)
set(HDF5_PREFER_PARALLEL OFF)
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets)
find_package(HDF5 REQUIRED COMPONENTS C)
# Reject anything resolved inside the desktop SDK first (its HDF5 is 2.x), comparing real paths.
get_filename_component(hdf5_root_real "${HDF5_ROOT}" REALPATH)
if(CHIPCAE_SDK_PREFIX)
    get_filename_component(sdk_real "${CHIPCAE_SDK_PREFIX}" REALPATH)
    foreach(item IN LISTS hdf5_root_real HDF5_INCLUDE_DIRS HDF5_C_LIBRARIES)
        get_filename_component(item_real "${item}" REALPATH)
        string(FIND "${item_real}/" "${sdk_real}/" sdk_at)
        if(sdk_at EQUAL 0)
            message(FATAL_ERROR "HDF5 resolved into the desktop SDK: ${item}")
        endif()
    endforeach()
endif()
if(NOT HDF5_VERSION MATCHES "^1\\.10\\.")
    message(FATAL_ERROR "HDF5 1.10 required, found '${HDF5_VERSION}' (${HDF5_INCLUDE_DIRS})")
endif()
message(STATUS "HDF5 1.10 variant: version=${HDF5_VERSION} root=${hdf5_root_real} libs=${HDF5_C_LIBRARIES}")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(reader_dir "${CMAKE_CURRENT_SOURCE_DIR}/../..")
# Derive the driver from the original acceptance source; fail if it drifts.
file(READ "${reader_dir}/tests/reader_tests.cpp" driver)
set(vtk_block [=[        const auto vtk = loadStoredVtk(good);
        check(vtk.object != nullptr,
              "legacy ResultSession open/loadStep returns owned VTK data: " + vtk.error.reason);
]=])
set(vtk_note [=[        std::cout << "NOTE non-square: legacy ResultSession/VTK load is not part of the HDF5 1.10 variant"
                  << std::endl;
]=])
foreach(piece "#include \"screen_field_reader/v1/ResultSessionAdapter.hpp\"\n" "#include <vtkDataObject.h>\n" "${vtk_block}")
    string(FIND "${driver}" "${piece}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "reader_tests.cpp changed; refresh the HDF5 1.10 variant derivation")
    endif()
endforeach()
string(REPLACE "#include \"screen_field_reader/v1/ResultSessionAdapter.hpp\"\n" "" driver "${driver}")
string(REPLACE "#include <vtkDataObject.h>\n" "" driver "${driver}")
string(REPLACE "${vtk_block}" "${vtk_note}" driver "${driver}")
string(FIND "${driver}" "loadStoredVtk" leftover_call)
if(NOT leftover_call EQUAL -1)
    message(FATAL_ERROR "unexpected VTK use left in derived driver")
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/reader_tests_hdf5_110.cpp" CONTENT "${driver}")
add_executable(screen_reader_hdf5_110
    "${reader_dir}/src/Reader.cpp" "${reader_dir}/src/SelectionModel.cpp" "${reader_dir}/src/ReaderWidget.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/reader_tests_hdf5_110.cpp" version_guard.cpp)
target_compile_features(screen_reader_hdf5_110 PRIVATE cxx_std_20)
# The desktop SDK include directory also carries HDF5 2.x headers (reached via Qt's
# -isystem); put the selected HDF5 first as plain -I so it always wins. version_guard
# static_asserts the header version in case this ever regresses.
target_include_directories(screen_reader_hdf5_110 BEFORE PRIVATE ${HDF5_INCLUDE_DIRS})
target_include_directories(screen_reader_hdf5_110 PRIVATE "${reader_dir}/include")
target_link_libraries(screen_reader_hdf5_110 PRIVATE Qt6::Widgets HDF5::HDF5)
# A selected HDF5 may live in a private prefix outside the loader's default paths. When
# enabled, put the directory of each resolved (symlink-free) HDF5 library on this test
# target's build RUNPATH only: no install RPATH, no LD_LIBRARY_PATH, no hard-coded path.
option(HDF5_110_BUILD_RPATH "Add the resolved HDF5 library directory to the test build RUNPATH" ON)
if(HDF5_110_BUILD_RPATH)
    set(hdf5_rpath "")
    foreach(lib IN LISTS HDF5_C_LIBRARIES)
        get_filename_component(lib_real "${lib}" REALPATH)
        get_filename_component(lib_dir "${lib_real}" DIRECTORY)
        list(APPEND hdf5_rpath "${lib_dir}")
    endforeach()
    list(REMOVE_DUPLICATES hdf5_rpath)
    set_property(TARGET screen_reader_hdf5_110 APPEND PROPERTY BUILD_RPATH ${hdf5_rpath})
    message(STATUS "HDF5 1.10 variant: test build RUNPATH += ${hdf5_rpath}")
endif()
# The SDK library directory (first in the Qt rpath) carries its own libcurl/pcre2 with
# different symbol versions, so the static linker cannot check the system HDF5's and
# the SDK Qt's transitive dependencies together. Leave those to the dynamic loader,
# which resolves each library's own dependencies. Because that hides missing symbols from
# the static linker, the tests run with LD_BIND_NOW=1 (the loader binds every symbol of
# every library at startup) and check_linkgraph.py fails on any ldd -r undefined symbol;
# the negative test below proves both reject a missing symbol. version_guard then proves
# at run time which HDF5 is mapped and the full acceptance exercises it.
target_link_options(screen_reader_hdf5_110 PRIVATE "LINKER:--allow-shlib-undefined")
target_compile_options(screen_reader_hdf5_110 PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic;-Werror>)
add_test(NAME screen_desktop_reader_hdf5_110_linkgraph COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/check_linkgraph.py" --require-bind-now "$<TARGET_FILE:screen_reader_hdf5_110>")
set_tests_properties(screen_desktop_reader_hdf5_110_linkgraph PROPERTIES TIMEOUT 30 LABELS "screen;M7;hdf5-110"
    ENVIRONMENT "LD_BIND_NOW=1")
add_test(NAME screen_desktop_reader_hdf5_110 COMMAND "${Python3_EXECUTABLE}"
    "${reader_dir}/tests/run_acceptance.py"
    --fixtures "${reader_dir}/fixtures"
    --output "${CMAKE_CURRENT_BINARY_DIR}/reader-output"
    --reader "$<TARGET_FILE:screen_reader_hdf5_110>")
set_tests_properties(screen_desktop_reader_hdf5_110 PROPERTIES TIMEOUT 300
    LABELS "screen;M7;hdf5-110" ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LD_BIND_NOW=1")
# Counter-example: a library with a missing symbol, linked the same way, must be rejected
# by LD_BIND_NOW=1 and by check_linkgraph.py (ldd -r).
add_library(h110_negative_missing SHARED negative/missing_symbol.c)
add_executable(h110_negative_probe negative/probe.c)
target_link_libraries(h110_negative_probe PRIVATE h110_negative_missing)
target_link_options(h110_negative_probe PRIVATE "LINKER:--allow-shlib-undefined")
add_test(NAME screen_desktop_reader_hdf5_110_undefined_negative COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/negative/check_undefined_negative.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/check_linkgraph.py" "$<TARGET_FILE:h110_negative_probe>")
set_tests_properties(screen_desktop_reader_hdf5_110_undefined_negative PROPERTIES TIMEOUT 30
    LABELS "screen;M7;hdf5-110")
