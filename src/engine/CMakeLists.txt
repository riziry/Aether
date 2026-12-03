# SPDX-License-Identifier: GPL-3.0-or-later
# aether_engine: measurement engines, analysis thread, signal generator routing. No UI dependencies.
add_library(aether_engine STATIC
    src/audio_engine.cpp
    src/channels.cpp
    src/ir_measurement.cpp
    src/line_check.cpp
    src/output_mixer.cpp
    src/spectrum_engine.cpp
    src/spl_engine.cpp
    src/transfer_engine.cpp
)
add_library(aether::engine ALIAS aether_engine)
target_include_directories(aether_engine PUBLIC include PRIVATE src)
target_link_libraries(aether_engine PUBLIC aether_dsp aether_audio)
target_compile_features(aether_engine PUBLIC cxx_std_23)
aether_configure_target(aether_engine)
