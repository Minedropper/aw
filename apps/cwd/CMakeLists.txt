add_executable(cwd main.cpp)
target_link_libraries(cwd PRIVATE
    cw::project_options cw::cw_core cw::cw_db cw::cw_dsp cw::cw_sched cw::cw_engine cw::cw_stream)
install(TARGETS cwd RUNTIME DESTINATION bin)
