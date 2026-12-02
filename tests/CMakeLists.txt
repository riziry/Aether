# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(aether_tests
    test_fft_window_spectrum.cpp
    test_weighting_filters.cpp
    test_transfer_delay.cpp
    test_ir_sti.cpp
    test_spl_generator.cpp
    test_engine_data.cpp
    test_field_audit.cpp
)
target_link_libraries(aether_tests PRIVATE aether_dsp aether_audio aether_engine aether_data aether_sqlite aether_catch2)
aether_configure_target(aether_tests)
aether_static_runtime(aether_tests)

add_test(NAME aether_dsp_tests COMMAND aether_tests "~[engine]" --order rand --warn NoAssertions)
add_test(NAME aether_engine_tests COMMAND aether_tests "[engine]" --warn NoAssertions)
