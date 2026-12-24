add_library(chipcae_coupling
    src/coupler.cpp
    src/field_mapper.cpp
    src/thermal_mechanic_map.cpp
)
add_library(chipcae::coupling ALIAS chipcae_coupling)

target_include_directories(chipcae_coupling
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(chipcae_coupling PUBLIC chipcae::core)
chipcae_set_warnings(chipcae_coupling)

if(CHIPCAE_ENABLE_PRECICE)
    target_sources(chipcae_coupling PRIVATE src/precice_adapter.cpp)
endif()

target_sources(chipcae_coupling PRIVATE src/step_loop.cpp)

target_sources(chipcae_coupling PRIVATE src/control_channel.cpp)
target_link_libraries(chipcae_coupling PUBLIC chipcae::io)
target_sources(chipcae_coupling PRIVATE src/run_control.cpp)
target_sources(chipcae_coupling PRIVATE src/residual_decimator.cpp)

if(CHIPCAE_ENABLE_JSONCONS AND NOT TARGET chipcae_trace_reader)
    add_subdirectory(trace_reader)
endif()

if(CHIPCAE_ENABLE_JSONCONS)
    add_subdirectory(external_field)
endif()

if(CHIPCAE_ENABLE_JSONCONS)
    add_subdirectory(rb1_binding)
endif()
