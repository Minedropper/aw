add_library(cw_sdk INTERFACE)
add_library(cw::sdk ALIAS cw_sdk)
target_include_directories(cw_sdk INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
install(DIRECTORY include/ DESTINATION include)
