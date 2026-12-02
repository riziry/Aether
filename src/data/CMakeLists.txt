# SPDX-License-Identifier: GPL-3.0-or-later
# aether_data: sessions, traces, targets, data library (SQLite) and SPL logs. No UI dependencies.
add_library(aether_data STATIC
    src/json_io.cpp
    src/library.cpp
    src/model.cpp
    src/sha256.cpp
)
add_library(aether::data ALIAS aether_data)
target_include_directories(aether_data PUBLIC include)
target_link_libraries(aether_data PUBLIC aether_engine aether_json PRIVATE aether_sqlite)
target_compile_features(aether_data PUBLIC cxx_std_23)
aether_configure_target(aether_data)
