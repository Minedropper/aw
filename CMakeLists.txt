cmake_minimum_required(VERSION 3.24)

project(CarrierWave
    VERSION 1.0.0
    DESCRIPTION "CarrierWave Broadcast Suite - next generation radio broadcast ecosystem"
    HOMEPAGE_URL "https://carrierwave.systems"
    LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

include(CarrierWaveOptions)
include(CompilerWarnings)

# ---------------------------------------------------------------------------
# Optional third-party integrations. Every one of these is genuinely optional:
# the headless engine, scheduler, database and streaming stack build and run
# with nothing but a C++23 compiler and SQLite.
# ---------------------------------------------------------------------------
find_package(Threads REQUIRED)

find_package(SQLite3)
if(NOT SQLite3_FOUND)
    message(FATAL_ERROR "SQLite3 development files are required. "
                        "Install libsqlite3-dev / sqlite3 (vcpkg: sqlite3).")
endif()

if(CW_WITH_OPENSSL)
    find_package(OpenSSL COMPONENTS Crypto SSL)
    if(NOT OpenSSL_FOUND)
        message(STATUS "OpenSSL not found - credential encryption and TLS streaming disabled")
        set(CW_WITH_OPENSSL OFF CACHE BOOL "" FORCE)
    endif()
endif()

if(CW_WITH_FFMPEG)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(FFMPEG IMPORTED_TARGET libavformat libavcodec libavutil libswresample)
    endif()
    if(NOT FFMPEG_FOUND)
        message(STATUS "FFmpeg not found - falling back to the built-in WAV/AIFF decoders")
        set(CW_WITH_FFMPEG OFF CACHE BOOL "" FORCE)
    endif()
endif()

if(CW_BUILD_GUI)
    find_package(Qt6 6.4 COMPONENTS Core Gui Widgets Svg Network Concurrent)
    if(NOT Qt6_FOUND)
        message(STATUS "Qt 6 not found - GUI application will not be built")
        set(CW_BUILD_GUI OFF CACHE BOOL "" FORCE)
    else()
        set(CMAKE_AUTOMOC ON)
        set(CMAKE_AUTORCC ON)
        set(CMAKE_AUTOUIC ON)
    endif()
endif()

add_subdirectory(sdk)
add_subdirectory(libs/core)
add_subdirectory(libs/dsp)
add_subdirectory(libs/db)
add_subdirectory(libs/sched)
add_subdirectory(libs/stream)
add_subdirectory(libs/engine)
add_subdirectory(apps/cwd)
add_subdirectory(apps/cw-cli)

if(CW_BUILD_GUI)
    add_subdirectory(apps/cw-studio)
endif()

add_subdirectory(examples)

if(CW_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

include(Packaging)

message(STATUS "")
message(STATUS "CarrierWave ${PROJECT_VERSION} configuration")
message(STATUS "  build type ......... ${CMAKE_BUILD_TYPE}")
message(STATUS "  GUI (Qt 6) ......... ${CW_BUILD_GUI}")
message(STATUS "  tests .............. ${CW_BUILD_TESTS}")
message(STATUS "  FFmpeg ............. ${CW_WITH_FFMPEG}")
message(STATUS "  OpenSSL ............ ${CW_WITH_OPENSSL}")
message(STATUS "  LTO ................ ${CW_ENABLE_LTO}")
message(STATUS "")
