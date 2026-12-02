# SPDX-License-Identifier: GPL-3.0-or-later
# aether_audio: device abstraction, real-time streams, audio file I/O. No UI dependencies.
add_library(aether_audio STATIC
    src/audio_file.cpp
    src/common.cpp
    src/file_backend.cpp
)
add_library(aether::audio ALIAS aether_audio)
target_include_directories(aether_audio PUBLIC include PRIVATE src)
target_compile_features(aether_audio PUBLIC cxx_std_23)
aether_configure_target(aether_audio)

find_package(Threads REQUIRED)
target_link_libraries(aether_audio PUBLIC Threads::Threads)

if(WIN32)
    target_sources(aether_audio PRIVATE src/wasapi_backend.cpp)
    target_link_libraries(aether_audio PRIVATE ole32 avrt)
endif()

if(TARGET aether_rtaudio)
    target_sources(aether_audio PRIVATE src/rtaudio_backend.cpp)
    target_link_libraries(aether_audio PRIVATE aether_rtaudio)
    target_compile_definitions(aether_audio PRIVATE AETHER_HAVE_RTAUDIO)
endif()
