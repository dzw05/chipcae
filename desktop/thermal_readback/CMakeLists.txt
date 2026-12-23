cmake_minimum_required(VERSION 3.20)
# Use the pinned desktop SDK compiler, including in the BF1 leaf queue.
if(CMAKE_PREFIX_PATH AND NOT DEFINED CMAKE_CXX_COMPILER)
    find_program(DESKTOP_CXX NAMES x86_64-conda-linux-gnu-g++ HINTS "${CMAKE_PREFIX_PATH}/bin" NO_DEFAULT_PATH REQUIRED)
    set(CMAKE_CXX_COMPILER "${DESKTOP_CXX}" CACHE FILEPATH "Desktop SDK compiler")
endif()
project(ChipcaeThermalReadback LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_AUTOMOC ON)
include(../cmake/Dependencies.cmake)
add_library(thermal_desktop_consumer ../io/ResultSession.cpp ../../io/src/event_log.cpp
    ../viewer/ResultView.cpp ../viewer/ResultView.hpp)
target_include_directories(thermal_desktop_consumer PUBLIC ../io ../viewer ../../io/include)
target_link_libraries(thermal_desktop_consumer PUBLIC Qt6::Core Qt6::Widgets Qt6::OpenGLWidgets
    ${VTK_LIBRARIES} PRIVATE VTK::hdf5)
add_executable(chipcae-thermal-readback main.cpp)
target_link_libraries(chipcae-thermal-readback PRIVATE thermal_desktop_consumer)
vtk_module_autoinit(TARGETS thermal_desktop_consumer chipcae-thermal-readback MODULES ${VTK_LIBRARIES})
enable_testing()
add_test(NAME desktop_thermal_readback COMMAND chipcae-thermal-readback --self-test)
set_tests_properties(desktop_thermal_readback PROPERTIES TIMEOUT 90 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Exercise the unchanged VTKHDF path beside the new audit reader.
find_program(THERMAL_FIXTURE_PYTHON NAMES python3 REQUIRED)
add_executable(desktop_result_io ../tests/result_io_test.cpp)
target_link_libraries(desktop_result_io PRIVATE thermal_desktop_consumer)
vtk_module_autoinit(TARGETS desktop_result_io MODULES ${VTK_LIBRARIES})
add_test(NAME desktop_result_fixtures COMMAND ${THERMAL_FIXTURE_PYTHON}
    ${CMAKE_CURRENT_SOURCE_DIR}/../tests/result_fixtures.py ${CMAKE_CURRENT_BINARY_DIR}/result-samples)
set_tests_properties(desktop_result_fixtures PROPERTIES FIXTURES_SETUP result_samples TIMEOUT 60)
add_test(NAME desktop_result_io COMMAND desktop_result_io ${CMAKE_CURRENT_BINARY_DIR}/result-samples)
set_tests_properties(desktop_result_io PROPERTIES FIXTURES_REQUIRED result_samples TIMEOUT 90)
