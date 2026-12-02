# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(aether-cli main.cpp)
target_link_libraries(aether-cli PRIVATE aether_dsp aether_audio aether_engine aether_data)
aether_configure_target(aether-cli)
aether_static_runtime(aether-cli)
install(TARGETS aether-cli RUNTIME DESTINATION bin)
