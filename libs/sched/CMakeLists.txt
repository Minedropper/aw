cw_add_library(cw_sched
    SOURCES
        src/Scheduler.cpp
    PUBLIC_INCLUDE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PUBLIC_DEPS
        cw::cw_core
        cw::cw_db)
