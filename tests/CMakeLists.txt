# CarrierWave test suites.
#
# The harness is dependency-free on purpose: build agents that are air-gapped or
# locked to a corporate mirror can still run the full suite, and a broadcaster
# validating a release build never has to fetch anything.

function(cw_add_test_suite name)
    cmake_parse_arguments(ARG "" "" "SOURCES;DEPS" ${ARGN})

    add_executable(${name} ${ARG_SOURCES})
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(${name} PRIVATE cw::project_options ${ARG_DEPS})

    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 300)
endfunction()

# Signal-processing correctness: EBU R128, true peak, dynamics, filters.
cw_add_test_suite(cw_test_dsp
    SOURCES test_dsp.cpp
    DEPS    cw::cw_core cw::cw_dsp)

# Foundations, persistence, scheduling and end-to-end playout.
cw_add_test_suite(cw_test_system
    SOURCES test_system.cpp
    DEPS    cw::cw_core cw::cw_dsp cw::cw_db cw::cw_sched cw::cw_engine)

# The plugin host is tested against the real example plugin, loaded through the
# real loader - a mock would prove nothing about dlopen, ABI checks or symbol
# resolution, which is exactly where plugin hosting goes wrong.
target_compile_definitions(cw_test_system PRIVATE
    CW_PLUGIN_TEST_DIR="${CMAKE_BINARY_DIR}/plugins")
add_dependencies(cw_test_system tilt_eq)

# Smoke test: the CLI must start, report its version and pass its own self test.
add_test(NAME cw_cli_selftest COMMAND cw-cli selftest)
set_tests_properties(cw_cli_selftest PROPERTIES TIMEOUT 120)
