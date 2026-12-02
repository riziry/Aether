# SPDX-License-Identifier: GPL-3.0-or-later
# Common compiler configuration for AETHER targets (MSVC 2022 is the primary toolchain; GCC/MinGW-w64
# and Clang are supported for development and CI).

function(aether_configure_target target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /EHsc /bigobj
                                                 /wd4251 /wd4127)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow -Wnon-virtual-dtor -Woverloaded-virtual
                                                 -Wno-unused-parameter -Wno-missing-field-initializers)
    endif()
    if(WIN32)
        target_compile_definitions(${target} PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN
                                                     UNICODE _UNICODE)
    endif()
endfunction()

# Stand-alone executables without Qt are linked statically on MinGW so they run without the
# toolchain's runtime DLLs on PATH.
function(aether_static_runtime target)
    if(MINGW)
        target_link_options(${target} PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endfunction()
