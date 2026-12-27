cmake_minimum_required(VERSION 3.20)
project(ChipcaeDesktop VERSION 0.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
option(CHIPCAE_BUILD_TESTS "Build desktop smoke tests" ON)
include(cmake/Dependencies.cmake)
include(cmake/ProtocolGeneration.cmake)
chipcae_generate_protocol()
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/document-schema")
foreach(schema case-1.0 parameters run-profile-1.0 stack-0.2)
    configure_file("../schema/${schema}.schema.json"
        "document-schema/${schema}.schema.json" COPYONLY)
endforeach()
add_subdirectory(identity)
add_library(chipcae_document document/ProjectIdentityContext.cpp document/ProjectIdentityContext.hpp
    document/CaseDocument.cpp document/CaseDocument.hpp
    forms/SchemaValidator.cpp forms/SchemaValidator.hpp)
target_include_directories(chipcae_document PUBLIC document forms)
target_link_libraries(chipcae_document PUBLIC Qt6::Core jsoncons::jsoncons chipcae_project_identity)
target_compile_definitions(chipcae_document PRIVATE
    CHIPCAE_SCHEMA_DIR="${CMAKE_CURRENT_BINARY_DIR}/document-schema")
add_library(chipcae_desktop_ui src/MainWindow.cpp src/MainWindow.hpp
    import/ImportController.cpp import/ImportController.hpp
    import/ImportSourceDialog.cpp import/ImportSourceDialog.hpp
    import/DefectsDialog.cpp import/DefectsDialog.hpp
    import/MaterialMapMissingDialog.cpp import/MaterialMapMissingDialog.hpp
    workers/PreviewWorker.cpp workers/PreviewWorker.hpp
    stack/StackEditor.cpp stack/StackEditor.hpp stack/LayerModel.cpp stack/LayerModel.hpp
    tree/CaseTreeModel.cpp tree/CaseTreeModel.hpp
    tree/CaseTreeView.cpp tree/CaseTreeView.hpp
    forms/SchemaForm.cpp forms/SchemaForm.hpp forms/CaseOutline.cpp forms/CaseOutline.hpp)
target_include_directories(chipcae_desktop_ui PUBLIC src workers forms import stack tree)
target_link_libraries(chipcae_desktop_ui PUBLIC chipcae_document Qt6::Core Qt6::Gui Qt6::Widgets
    Qt6::OpenGLWidgets ${VTK_LIBRARIES} jsoncons::jsoncons)
target_compile_definitions(chipcae_desktop_ui PRIVATE CHIPCAE_REPOSITORY="${CMAKE_CURRENT_SOURCE_DIR}/..")
add_executable(chipcae-desktop src/main.cpp)
target_link_libraries(chipcae-desktop PRIVATE chipcae_desktop_ui chipcae_desktop_protocol)
vtk_module_autoinit(TARGETS chipcae_desktop_ui chipcae-desktop MODULES ${VTK_LIBRARIES})
if(CHIPCAE_BUILD_TESTS)
    enable_testing()
    foreach(test window render worker schema protocol)
        add_executable(desktop_${test}_smoke tests/${test}_smoke.cpp)
        if(test STREQUAL "schema")
            target_link_libraries(desktop_${test}_smoke PRIVATE jsoncons::jsoncons)
        elseif(test STREQUAL "protocol")
            target_link_libraries(desktop_${test}_smoke PRIVATE chipcae_desktop_protocol)
        elseif(test STREQUAL "render")
            target_link_libraries(desktop_${test}_smoke PRIVATE VTK::CommonCore VTK::CommonDataModel
                VTK::FiltersSources VTK::RenderingCore VTK::RenderingOpenGL2 VTK::IOImage)
            vtk_module_autoinit(TARGETS desktop_${test}_smoke MODULES VTK::RenderingOpenGL2)
        else()
            target_link_libraries(desktop_${test}_smoke PRIVATE chipcae_desktop_ui)
            vtk_module_autoinit(TARGETS desktop_${test}_smoke MODULES ${VTK_LIBRARIES})
        endif()
        add_test(NAME desktop_${test}_smoke COMMAND desktop_${test}_smoke)
        set_tests_properties(desktop_${test}_smoke PROPERTIES TIMEOUT 30)
    endforeach()
    set_tests_properties(desktop_window_smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # DISPLAY and VTK_DEFAULT_OPENGL_WINDOW are left to the caller: local Mesa EGL
    # (no DISPLAY) or CI Xvfb + vtkXOpenGLRenderWindow. Forcing DISPLAY= here would
    # hide the Xvfb display and regress the GitHub runner.
endif()

add_library(chipcae_desktop_results io/ResultSession.cpp io/ResultSession.hpp
    ../io/src/event_log.cpp)
target_include_directories(chipcae_desktop_results PUBLIC io ../io/include)
target_link_libraries(chipcae_desktop_results PUBLIC Qt6::Core VTK::CommonDataModel
    VTK::IOHDF PRIVATE VTK::hdf5)
if(CHIPCAE_BUILD_TESTS)
    add_executable(desktop_document tests/document_test.cpp)
    target_link_libraries(desktop_document PRIVATE chipcae_document)
    target_compile_definitions(desktop_document PRIVATE
        DOCUMENT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../schema/examples")
    add_test(NAME desktop_document COMMAND desktop_document)
    add_executable(desktop_result_io tests/result_io_test.cpp)
    target_link_libraries(desktop_result_io PRIVATE chipcae_desktop_results
        VTK::RenderingOpenGL2 VTK::RenderingCore)
    vtk_module_autoinit(TARGETS desktop_result_io MODULES VTK::RenderingOpenGL2)
    find_program(CHIPCAE_FIXTURE_PYTHON NAMES python3 python HINTS "${CMAKE_PREFIX_PATH}/bin" REQUIRED)
    add_test(NAME desktop_result_fixtures COMMAND ${CHIPCAE_FIXTURE_PYTHON}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/result_fixtures.py ${CMAKE_CURRENT_BINARY_DIR}/result-samples)
    set_tests_properties(desktop_result_fixtures PROPERTIES FIXTURES_SETUP result_samples)
    add_test(NAME desktop_result_io COMMAND desktop_result_io ${CMAKE_CURRENT_BINARY_DIR}/result-samples)
    # Do not force DISPLAY= (same CI EGL pitfall as desktop_render_smoke).
    set_tests_properties(desktop_result_io PROPERTIES FIXTURES_REQUIRED result_samples
        TIMEOUT 90)
    add_executable(desktop_forms_test tests/forms_test.cpp)
    target_link_libraries(desktop_forms_test PRIVATE chipcae_desktop_ui)
    target_compile_definitions(desktop_forms_test PRIVATE CHIPCAE_REPOSITORY="${CMAKE_CURRENT_SOURCE_DIR}/..")
    add_test(NAME desktop_forms COMMAND desktop_forms_test)
    set_tests_properties(desktop_forms PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
endif()

add_library(chipcae_desktop_preview preview/PreviewController.cpp preview/PreviewController.hpp
    preview/PreviewOptions.cpp preview/PreviewOptions.hpp)
target_include_directories(chipcae_desktop_preview PUBLIC preview)
target_link_libraries(chipcae_desktop_preview PUBLIC chipcae_desktop_ui chipcae_desktop_results)
if(CHIPCAE_BUILD_TESTS)
    add_executable(desktop_preview tests/preview_test.cpp)
    target_link_libraries(desktop_preview PRIVATE chipcae_desktop_preview)
    target_compile_definitions(desktop_preview PRIVATE
        PREVIEW_PYTHON="${CHIPCAE_FIXTURE_PYTHON}"
        PREVIEW_MOCK="${CMAKE_CURRENT_SOURCE_DIR}/tools/mock_preview.py")
    add_test(NAME desktop_preview COMMAND desktop_preview ${CMAKE_CURRENT_BINARY_DIR}/result-samples)
    set_tests_properties(desktop_preview PROPERTIES FIXTURES_REQUIRED result_samples TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(CHIPCAE_BUILD_TESTS)
    find_program(CHIPCAE_IMPORT_PYTHON NAMES python python3 REQUIRED)
    add_executable(desktop_import_test tests/import_test.cpp)
    target_link_libraries(desktop_import_test PRIVATE chipcae_desktop_ui)
    target_compile_definitions(desktop_import_test PRIVATE
        FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../schema/examples"
        MOCK_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tools/mock_import.py"
        PYTHON_EXECUTABLE="${CHIPCAE_IMPORT_PYTHON}")
    add_test(NAME desktop_import COMMAND desktop_import_test)
    add_test(NAME desktop_import_dialog COMMAND desktop_import_test --dialog)
    set_tests_properties(desktop_import desktop_import_dialog PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
endif()

add_library(chipcae_local_jobs jobs/JobTypes.cpp jobs/JobTypes.hpp
    jobs/ProfileMapper.cpp jobs/ProfileMapper.hpp jobs/LocalJobService.cpp jobs/LocalJobService.hpp)
target_include_directories(chipcae_local_jobs PUBLIC jobs)
target_link_libraries(chipcae_local_jobs PUBLIC chipcae_desktop_ui chipcae_desktop_protocol)
if(CHIPCAE_BUILD_TESTS)
    add_executable(desktop_launcher tests/launcher_test.cpp)
    target_link_libraries(desktop_launcher PRIVATE chipcae_local_jobs)
    target_compile_definitions(desktop_launcher PRIVATE CHIPCAE_REPOSITORY="${CMAKE_CURRENT_SOURCE_DIR}/..")
    add_test(NAME desktop_launcher COMMAND desktop_launcher)
    set_tests_properties(desktop_launcher PROPERTIES TIMEOUT 45)
endif()
if(CHIPCAE_BUILD_TESTS)
    add_test(NAME desktop_launcher_control_reader
        COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/tests/launcher_control_test.py")
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(desktop_stack tests/stack_editor_test.cpp)
    target_link_libraries(desktop_stack PRIVATE chipcae_desktop_ui)
    target_compile_definitions(desktop_stack PRIVATE
        DOCUMENT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../schema/examples")
    add_test(NAME desktop_stack COMMAND desktop_stack)
    set_tests_properties(desktop_stack PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    add_executable(desktop_tree tests/tree_test.cpp)
    target_link_libraries(desktop_tree PRIVATE chipcae_desktop_ui)
    target_compile_definitions(desktop_tree PRIVATE CHIPCAE_REPOSITORY="${CMAKE_CURRENT_SOURCE_DIR}/..")
    add_test(NAME desktop_tree COMMAND desktop_tree)
    set_tests_properties(desktop_tree PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
endif()

add_library(chipcae_desktop_viewer viewer/ResultView.cpp viewer/ResultView.hpp
    viewer/ResultControls.cpp viewer/ResultControls.hpp)
target_include_directories(chipcae_desktop_viewer PUBLIC viewer)
target_link_libraries(chipcae_desktop_viewer PUBLIC chipcae_desktop_results Qt6::Widgets
    Qt6::OpenGLWidgets ${VTK_LIBRARIES} VTK::FiltersExtraction VTK::FiltersGeneral
    VTK::RenderingAnnotation)
vtk_module_autoinit(TARGETS chipcae_desktop_viewer MODULES ${VTK_LIBRARIES})
if(CHIPCAE_BUILD_TESTS)
    foreach(test viewer viewer_capture)
        add_executable(desktop_${test} tests/${test}_test.cpp)
        target_link_libraries(desktop_${test} PRIVATE chipcae_desktop_viewer)
        vtk_module_autoinit(TARGETS desktop_${test} MODULES ${VTK_LIBRARIES})
        if(test STREQUAL "viewer_capture")
            set(test_name desktop_capture)
        else()
            set(test_name desktop_viewer)
        endif()
        add_test(NAME ${test_name} COMMAND desktop_${test} ${CMAKE_CURRENT_BINARY_DIR}/result-samples
            ${CMAKE_CURRENT_BINARY_DIR})
        set_tests_properties(${test_name} PROPERTIES FIXTURES_REQUIRED result_samples
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    endforeach()
endif()

add_library(chipcae_monitor monitor/EventCodec.cpp monitor/EventCodec.hpp
    monitor/EventTailer.cpp monitor/EventTailer.hpp monitor/RunMonitor.cpp monitor/RunMonitor.hpp
    monitor/ResidualChart.cpp monitor/ResidualChart.hpp)
target_include_directories(chipcae_monitor PUBLIC monitor)
target_link_libraries(chipcae_monitor PUBLIC chipcae_local_jobs chipcae_desktop_results
    chipcae_desktop_protocol Qt6::Widgets Qt6::OpenGLWidgets ${VTK_LIBRARIES})
target_link_libraries(chipcae_desktop_ui PUBLIC chipcae_monitor)
vtk_module_autoinit(TARGETS chipcae_monitor MODULES ${VTK_LIBRARIES})
if(CHIPCAE_BUILD_TESTS)
    add_executable(desktop_monitor tests/monitor_test.cpp)
    target_link_libraries(desktop_monitor PRIVATE chipcae_monitor chipcae_desktop_ui VTK::IOImage)
    target_compile_definitions(desktop_monitor PRIVATE CHIPCAE_REPOSITORY="${CMAKE_CURRENT_SOURCE_DIR}/..")
    vtk_module_autoinit(TARGETS desktop_monitor MODULES ${VTK_LIBRARIES})
    add_test(NAME desktop_monitor COMMAND desktop_monitor)
    add_test(NAME desktop_monitor_broker_lifetime COMMAND desktop_monitor --broker-lifetime)
    add_test(NAME desktop_monitor_invalid_manifest COMMAND desktop_monitor --invalid-manifest)
    set_tests_properties(desktop_monitor desktop_monitor_broker_lifetime desktop_monitor_invalid_manifest
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(desktop_window_wire tests/window_wire_test.cpp)
    target_link_libraries(desktop_window_wire PRIVATE chipcae_desktop_ui chipcae_desktop_viewer chipcae_desktop_results)
    target_compile_definitions(desktop_window_wire PRIVATE
        CHIPCAE_REPOSITORY="${CMAKE_CURRENT_SOURCE_DIR}/.."
        PYTHON_EXECUTABLE="${CHIPCAE_IMPORT_PYTHON}"
        MOCK_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tools/mock_import.py")
    vtk_module_autoinit(TARGETS desktop_window_wire MODULES ${VTK_LIBRARIES})
    add_test(NAME desktop_window_wire COMMAND desktop_window_wire ${CMAKE_CURRENT_BINARY_DIR}/result-samples)
    set_tests_properties(desktop_window_wire PROPERTIES FIXTURES_REQUIRED result_samples
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 90)
endif()

target_link_libraries(chipcae_desktop_ui PUBLIC chipcae_desktop_viewer)
if(CHIPCAE_BUILD_TESTS)
    add_executable(desktop_config tests/config_test.cpp)
    target_include_directories(desktop_config PRIVATE config)
    target_link_libraries(desktop_config PRIVATE Qt6::Core)
    target_compile_definitions(desktop_config PRIVATE
        CONFIG_CONTRACT="${CMAKE_CURRENT_SOURCE_DIR}/contracts/desktop-config.md")
    add_test(NAME desktop_config COMMAND desktop_config)
endif()

add_library(chipcae_desktop_config config/DesktopConfig.cpp config/DesktopConfig.hpp)
target_include_directories(chipcae_desktop_config PUBLIC config)
target_link_libraries(chipcae_desktop_config PUBLIC chipcae_local_jobs Qt6::Core)
target_link_libraries(chipcae-desktop PRIVATE chipcae_desktop_config)
if(CHIPCAE_BUILD_TESTS)
    target_link_libraries(desktop_config PRIVATE chipcae_desktop_config)
endif()

if(CHIPCAE_BUILD_TESTS)
    add_executable(desktop_window_submit tests/window_submit_test.cpp jobs/SubmitDialog.hpp)
    target_link_libraries(desktop_window_submit PRIVATE chipcae_desktop_ui
        chipcae_desktop_config chipcae_desktop_preview chipcae_local_jobs)
    target_compile_definitions(desktop_window_submit PRIVATE
        CHIPCAE_REPOSITORY="${CMAKE_CURRENT_SOURCE_DIR}/.."
        PYTHON_EXECUTABLE="${CHIPCAE_IMPORT_PYTHON}"
        PREVIEW_MOCK="${CMAKE_CURRENT_SOURCE_DIR}/tools/mock_preview.py")
    vtk_module_autoinit(TARGETS desktop_window_submit MODULES ${VTK_LIBRARIES})
    add_test(NAME desktop_window_submit COMMAND desktop_window_submit ${CMAKE_CURRENT_BINARY_DIR}/result-samples)
    set_tests_properties(desktop_window_submit PROPERTIES FIXTURES_REQUIRED result_samples
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
endif()

target_sources(chipcae_desktop_ui PRIVATE jobs/SubmitDialog.cpp provenance/Provenance.cpp)
target_include_directories(chipcae_desktop_ui PUBLIC provenance)
target_link_libraries(chipcae_desktop_ui PUBLIC chipcae_desktop_config chipcae_desktop_preview chipcae_local_jobs)
# D16 assembly helpers and acceptance tests.
target_sources(chipcae_desktop_ui PRIVATE assembly/AssemblyImport.cpp assembly/AssemblyImport.hpp)
target_include_directories(chipcae_desktop_ui PUBLIC assembly)
if(CHIPCAE_BUILD_TESTS)
    target_compile_definitions(desktop_tree PRIVATE
        ASSEMBLY_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/assembly")
    add_executable(desktop_assembly_import tests/assembly_import_test.cpp)
    target_link_libraries(desktop_assembly_import PRIVATE chipcae_desktop_ui)
    target_compile_definitions(desktop_assembly_import PRIVATE
        ASSEMBLY_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/assembly"
        CASE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../schema/examples"
        MOCK_ASSEMBLY_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tools/mock_assembly_import.py"
        PYTHON_EXECUTABLE="${CHIPCAE_IMPORT_PYTHON}")
    add_test(NAME desktop_assembly_import COMMAND desktop_assembly_import)
    set_tests_properties(desktop_assembly_import PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

add_subdirectory(screen_revision_editor)
target_link_libraries(chipcae_desktop_ui PUBLIC screen_revision_editor)
if(CHIPCAE_BUILD_TESTS)
    add_executable(project_identity_context_test document/identity_tests/context_test.cpp)
    target_link_libraries(project_identity_context_test PRIVATE chipcae_document)
    add_test(NAME project_identity_context COMMAND project_identity_context_test
        $<TARGET_FILE:chipcae-project-identity>)
    set_tests_properties(project_identity_context PROPERTIES TIMEOUT 30 LABELS "desktop;tierA")
endif()

add_library(desktop_identity_binding document/IdentityBinding.cpp)
target_link_libraries(desktop_identity_binding PUBLIC chipcae_document screen_revision_editor)
if(CHIPCAE_BUILD_TESTS)
    add_executable(identity_binding_test document/identity_tests/binding_test.cpp)
    target_link_libraries(identity_binding_test PRIVATE desktop_identity_binding)
    foreach(mode same failclosed stale reopen)
        add_test(NAME identity_binding_${mode} COMMAND identity_binding_test
            $<TARGET_FILE:chipcae-project-identity> ${mode})

        set_tests_properties(identity_binding_${mode} PROPERTIES TIMEOUT 30 LABELS "desktop;tierA")
    endforeach()
endif()

if(CHIPCAE_BUILD_TESTS)
 add_executable(selection_binding_test document/identity_tests/selection_binding_test.cpp)
 target_link_libraries(selection_binding_test PRIVATE desktop_identity_binding)
 foreach(mode selection source snapshot)
 add_test(NAME identity_binding_${mode} COMMAND selection_binding_test ${mode})
 set_tests_properties(identity_binding_${mode} PROPERTIES TIMEOUT 30 LABELS "desktop;tierA")
 endforeach()
endif()

add_library(desktop_preview_sink document/PreviewSinkV1.cpp)
target_link_libraries(desktop_preview_sink PUBLIC Qt6::Core)
if(CHIPCAE_BUILD_TESTS)
    add_executable(preview_sink_test document/identity_tests/preview_sink_test.cpp)
    target_link_libraries(preview_sink_test PRIVATE desktop_preview_sink)
    foreach(mode preview reply submit failclosed)
        add_test(NAME preview_sink_${mode} COMMAND preview_sink_test ${mode})
        set_tests_properties(preview_sink_${mode} PROPERTIES TIMEOUT 30 LABELS "desktop;tierA")
    endforeach()
endif()

# Regression: the original source must remain readable.
if(CHIPCAE_BUILD_TESTS)
add_executable(identity_unread_source_test document/identity_tests/unread_source_test.cpp)
target_link_libraries(identity_unread_source_test PRIVATE desktop_identity_binding)
target_compile_features(identity_unread_source_test PRIVATE cxx_std_20)
add_test(NAME identity_binding_unread_source COMMAND identity_unread_source_test)
set_tests_properties(identity_binding_unread_source PROPERTIES TIMEOUT 30 LABELS "desktop;tierA")
endif()
