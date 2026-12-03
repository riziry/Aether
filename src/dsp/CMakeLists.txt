# SPDX-License-Identifier: GPL-3.0-or-later
# aether_dsp: UI-independent, OS-independent signal processing library.
add_library(aether_dsp STATIC
    src/align.cpp
    src/assist.cpp
    src/averaging.cpp
    src/biquad.cpp
    src/delay.cpp
    src/excitation.cpp
    src/fft.cpp
    src/generator.cpp
    src/ir.cpp
    src/octave.cpp
    src/resample.cpp
    src/smoothing.cpp
    src/spectrum.cpp
    src/spl.cpp
    src/sti.cpp
    src/transfer.cpp
    src/truepeak.cpp
    src/weighting.cpp
    src/window.cpp
)
add_library(aether::dsp ALIAS aether_dsp)
target_include_directories(aether_dsp PUBLIC include)
target_link_libraries(aether_dsp PRIVATE aether_kissfft)
target_compile_features(aether_dsp PUBLIC cxx_std_23)
aether_configure_target(aether_dsp)
