# Shared warning and hardening configuration
include_guard(GLOBAL)

add_library(cw_project_options INTERFACE)
add_library(cw::project_options ALIAS cw_project_options)

if(MSVC)
    target_compile_options(cw_project_options INTERFACE
        /W4 /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8 /MP
        /wd4251   # dll-interface on STL members of exported types
        $<$<CONFIG:Release>:/O2 /Oi /Gy>)
    target_compile_definitions(cw_project_options INTERFACE
        NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
    if(CW_ENABLE_WERROR)
        target_compile_options(cw_project_options INTERFACE /WX)
    endif()
else()
    target_compile_options(cw_project_options INTERFACE
        -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wcast-align
        -Wunused -Woverloaded-virtual -Wnull-dereference -Wdouble-promotion
        -Wformat=2 -Wimplicit-fallthrough
        $<$<CONFIG:Release>:-O3>)
    if(CW_ENABLE_WERROR)
        target_compile_options(cw_project_options INTERFACE -Werror)
    endif()
    if(CW_ENABLE_ASAN)
        target_compile_options(cw_project_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(cw_project_options INTERFACE -fsanitize=address,undefined)
    endif()
    if(CW_ENABLE_TSAN)
        target_compile_options(cw_project_options INTERFACE -fsanitize=thread)
        target_link_options(cw_project_options INTERFACE -fsanitize=thread)
    endif()
endif()

# The DSP hot paths benefit from denormal flushing; correctness of the loudness
# meter still requires IEEE semantics, so fast-math stays opt-in and off by default.
if(CW_ENABLE_FAST_MATH AND NOT MSVC)
    target_compile_options(cw_project_options INTERFACE -ffp-contract=fast -fno-math-errno)
endif()

function(cw_add_library name)
    cmake_parse_arguments(ARG "" "" "SOURCES;PUBLIC_DEPS;PRIVATE_DEPS;PUBLIC_INCLUDE" ${ARGN})
    add_library(${name} STATIC ${ARG_SOURCES})
    add_library(cw::${name} ALIAS ${name})
    target_include_directories(${name} PUBLIC ${ARG_PUBLIC_INCLUDE})
    target_link_libraries(${name}
        PUBLIC  ${ARG_PUBLIC_DEPS}
        PRIVATE cw::project_options ${ARG_PRIVATE_DEPS})
    set_target_properties(${name} PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
endfunction()
