# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.25)

project(Aether
    VERSION 0.1.0
    DESCRIPTION "AETHER - open-source acoustic measurement and analysis platform"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(AETHER_BUILD_APP   "Build the Qt Quick desktop application" ON)
option(AETHER_BUILD_CLI   "Build the aether-cli command line tool" ON)
option(AETHER_BUILD_TESTS "Build the unit and integration tests" ON)
option(AETHER_WITH_RTAUDIO "Build the RtAudio backend (DirectSound; ASIO only with AETHER_ASIO_SDK_DIR)" ON)
set(AETHER_ASIO_SDK_DIR "" CACHE PATH
    "Steinberg ASIO SDK 2.3.3+ (GPLv3 option). Empty = build without ASIO. Never redistributed by this project.")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(AetherCompilerOptions)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

add_subdirectory(third_party)
add_subdirectory(src/dsp)
add_subdirectory(src/audio)
add_subdirectory(src/engine)
add_subdirectory(src/data)

if(AETHER_BUILD_CLI)
    add_subdirectory(src/cli)
endif()

if(AETHER_BUILD_APP)
    add_subdirectory(src/app)
endif()

if(AETHER_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

option(AETHER_BUILD_TOOLS "Build the field-audit harness (simulated scenarios with known answers)" ON)
if(AETHER_BUILD_TOOLS)
    add_subdirectory(tools)
endif()
