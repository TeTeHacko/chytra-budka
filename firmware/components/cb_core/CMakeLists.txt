# cb_core — framework-agnostic C++17 core (no Arduino, no ESP-IDF deps).
#
# Provides: cb::Vad, cb::ChunkedPoster, cb::Mode FSM, cb::Transport
# interface, cb::FlacEncoder.
# Compiles identically for Xtensa firmware target and Linux host (tests/native).
#
# cb::FlacEncoder wraps esphome/micro-flac (ESP Component Registry, declared
# in main/idf_component.yml). Native tests (firmware/tests/native) compile
# the same micro-flac sources on the host.

set(CB_CORE_SRCS
    "src/vad.cpp"
    "src/chunked_poster.cpp"
    "src/mode_fsm.cpp"
    "src/power_mode.cpp"
    "src/flac_encoder.cpp"
)

idf_component_register(
    SRCS ${CB_CORE_SRCS}
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esphome__micro-flac
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wpedantic)

