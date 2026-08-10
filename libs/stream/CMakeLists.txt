cw_add_library(cw_stream
    SOURCES
        src/Streaming.cpp
    PUBLIC_INCLUDE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PUBLIC_DEPS
        cw::cw_core
        cw::cw_dsp
        cw::cw_db)

if(CW_WITH_FFMPEG)
    target_compile_definitions(cw_stream PRIVATE CW_HAVE_FFMPEG=1)
    target_link_libraries(cw_stream PRIVATE PkgConfig::FFMPEG)
endif()

if(WIN32)
    target_link_libraries(cw_stream PUBLIC ws2_32)
endif()
