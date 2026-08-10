# Example plugin. It links against the SDK and nothing else - that is the whole
# point of the C ABI: a plugin needs no part of the CarrierWave runtime.
add_library(tilt_eq MODULE TiltEq.cpp)
target_link_libraries(tilt_eq PRIVATE cw::sdk)
set_target_properties(tilt_eq PROPERTIES
    PREFIX ""
    OUTPUT_NAME "tilt-eq"
    SUFFIX ".cwplugin"
    CXX_VISIBILITY_PRESET hidden
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins")
