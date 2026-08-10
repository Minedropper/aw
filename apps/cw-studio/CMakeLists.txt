set(CW_STUDIO_SOURCES
    main.cpp
    src/Theme.cpp
    src/Widgets.cpp
    src/EngineBridge.cpp
    src/Panels.cpp
    src/MainWindow.cpp)

qt_add_executable(cw-studio ${CW_STUDIO_SOURCES})

target_include_directories(cw-studio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_link_libraries(cw-studio PRIVATE
    cw::project_options
    cw::cw_core cw::cw_dsp cw::cw_db cw::cw_sched cw::cw_engine cw::cw_stream
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg)

set_target_properties(cw-studio PROPERTIES
    WIN32_EXECUTABLE ON
    MACOSX_BUNDLE ON
    MACOSX_BUNDLE_BUNDLE_NAME "CarrierWave Studio"
    MACOSX_BUNDLE_GUI_IDENTIFIER "systems.carrierwave.studio"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")

install(TARGETS cw-studio
    RUNTIME DESTINATION bin
    BUNDLE  DESTINATION .)
