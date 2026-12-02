# SPDX-License-Identifier: GPL-3.0-or-later
# Field-audit harness: simulated measurement scenarios with known answers (see docs/FIELD_AUDIT.md).
add_executable(aether-audit field_audit.cpp)
target_link_libraries(aether-audit PRIVATE aether_dsp aether_audio aether_engine aether_data aether_sqlite)
aether_configure_target(aether-audit)
aether_static_runtime(aether-audit)
