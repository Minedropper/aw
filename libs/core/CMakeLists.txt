configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/include/cw/core/Version.hpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/cw/core/Version.hpp"
    @ONLY)

cw_add_library(cw_core
    SOURCES
        src/Logger.cpp
        src/Application.cpp
        src/Crypto.cpp
        src/Aead.cpp
    PUBLIC_INCLUDE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
    PUBLIC_DEPS
        Threads::Threads)
