set(CW_ENGINE_SOURCES
    src/AudioEngine.cpp
    src/Automation.cpp
    src/PluginHost.cpp)

cw_add_library(cw_engine
    SOURCES ${CW_ENGINE_SOURCES}
    PUBLIC_INCLUDE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PUBLIC_DEPS
        cw::cw_core
        cw::cw_dsp
        cw::cw_db
        cw::cw_sched
        cw::sdk)
