# SPDX-License-Identifier: GPL-3.0-or-later
# Vendored third-party code. Licenses: see THIRD_PARTY_LICENSES.md at the repository root.

# KissFFT 131.2.0 (BSD-3-Clause), built in double precision.
add_library(aether_kissfft STATIC kissfft/kiss_fft.c kissfft/kiss_fftr.c)
target_include_directories(aether_kissfft SYSTEM PUBLIC kissfft)
target_compile_definitions(aether_kissfft PUBLIC kiss_fft_scalar=double)
set_target_properties(aether_kissfft PROPERTIES POSITION_INDEPENDENT_CODE ON)

# SQLite 3.54.1 amalgamation (public domain).
add_library(aether_sqlite STATIC sqlite/sqlite3.c)
target_include_directories(aether_sqlite SYSTEM PUBLIC sqlite)
target_compile_definitions(aether_sqlite PRIVATE
    SQLITE_THREADSAFE=1 SQLITE_DQS=0 SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_DEFAULT_FOREIGN_KEYS=1 SQLITE_ENABLE_FTS5)
if(NOT MSVC)
    target_compile_options(aether_sqlite PRIVATE -w)
endif()

# nlohmann/json 3.12.0 (MIT), header only.
add_library(aether_json INTERFACE)
target_include_directories(aether_json SYSTEM INTERFACE nlohmann/include)

# Catch2 3.16.1 amalgamated (BSL-1.0), tests only.
if(AETHER_BUILD_TESTS)
    add_library(aether_catch2 STATIC catch2/catch_amalgamated.cpp)
    target_include_directories(aether_catch2 SYSTEM PUBLIC catch2)
    target_compile_features(aether_catch2 PUBLIC cxx_std_17)
endif()

# RtAudio 6.0.1 (MIT-style licence): DirectSound backend, ASIO only when the user provides the SDK.
if(AETHER_WITH_RTAUDIO AND WIN32)
    add_library(aether_rtaudio STATIC rtaudio/RtAudio.cpp)
    target_include_directories(aether_rtaudio SYSTEM PUBLIC rtaudio)
    target_compile_definitions(aether_rtaudio PUBLIC __WINDOWS_DS__)
    target_link_libraries(aether_rtaudio PUBLIC dsound ole32 winmm uuid)
    if(AETHER_ASIO_SDK_DIR)
        if(NOT EXISTS "${AETHER_ASIO_SDK_DIR}/common/asio.cpp")
            message(FATAL_ERROR "AETHER_ASIO_SDK_DIR does not look like the Steinberg ASIO SDK: ${AETHER_ASIO_SDK_DIR}")
        endif()
        target_sources(aether_rtaudio PRIVATE
            "${AETHER_ASIO_SDK_DIR}/common/asio.cpp"
            "${AETHER_ASIO_SDK_DIR}/host/asiodrivers.cpp"
            "${AETHER_ASIO_SDK_DIR}/host/pc/asiolist.cpp")
        target_include_directories(aether_rtaudio SYSTEM PUBLIC
            "${AETHER_ASIO_SDK_DIR}/common" "${AETHER_ASIO_SDK_DIR}/host" "${AETHER_ASIO_SDK_DIR}/host/pc")
        target_compile_definitions(aether_rtaudio PUBLIC __WINDOWS_ASIO__)
        message(STATUS "AETHER: ASIO enabled from ${AETHER_ASIO_SDK_DIR}")
    endif()
    if(NOT MSVC)
        target_compile_options(aether_rtaudio PRIVATE -w)
    endif()
endif()
