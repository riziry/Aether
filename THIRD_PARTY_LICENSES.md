# Third-party components and licence review

AETHER is licensed under **GPL-3.0-or-later** (see `LICENSE`). This file lists every third-party component that is
compiled into, linked with, or distributed alongside AETHER, and records why each one is compatible with that licence.

| Component | Version | Licence | How it is used | Location |
|---|---|---|---|---|
| Qt (Core, Gui, Quick, QuickControls2, Qml, Network) | 6.12.1 | LGPL-3.0 / GPL-3.0 (open-source option) | Desktop application, dynamically linked | system / Qt installation |
| Qt WebSockets | 6.12.1 | LGPL-3.0 / GPL-3.0 | Remote monitoring WebSocket stream | system / Qt installation |
| Qt HTTP Server | 6.12.1 | **GPL-3.0** (open-source option) | REST API and LAN web viewer | system / Qt installation |
| KissFFT | 131.2.0 | BSD-3-Clause | Default FFT backend (double precision) | `third_party/kissfft` |
| nlohmann/json | 3.12.0 | MIT | Session / configuration serialisation | `third_party/nlohmann` |
| SQLite | 3.54.1 | Public domain | Data library, calibration history, SPL logs | `third_party/sqlite` |
| RtAudio | 6.0.1 | RtAudio licence (MIT-style; non-binding request to send modifications upstream) | DirectSound backend; ASIO when the user supplies the SDK | `third_party/rtaudio` (only `RtAudio.cpp/.h`) |
| Catch2 | 3.16.1 | BSL-1.0 | Unit and integration tests only (not distributed with the application) | `third_party/catch2` |
| viridis / inferno colour-map polynomial fits (Matt Zucker) | — | CC0 / public domain | Spectrograph palettes | `src/app/spectrogramview.cpp` |
| GNU GCC runtime (MinGW-w64 builds only: libstdc++, libgcc) | 15.1 | GPL-3.0 with GCC Runtime Library Exception | C++ runtime when built with MinGW-w64 | toolchain |
| winpthreads (MinGW-w64 builds only) | — | MIT / BSD-style | Threading runtime when built with MinGW-w64 | toolchain |
| Microsoft Windows APIs (WASAPI, MMDevice, AVRT, DirectSound, COM) | — | System libraries | Audio I/O | Windows |

## Compatibility notes

- **Qt**: the GPL-3.0 option of Qt HTTP Server is compatible with GPL-3.0-or-later. The LGPL modules are linked
  dynamically; because AETHER itself is GPL, the complete corresponding source is available anyway.
- **BSD-3-Clause, MIT, BSL-1.0, public domain, CC0**: permissive; their copyright notices are kept next to the
  vendored sources (`third_party/*/LICENSE*`, `COPYING`) and must be reproduced in binary distributions.
- **RtAudio**: permissive licence; the vendored copy deliberately excludes the ASIO SDK headers that ship in the
  RtAudio repository (`include/asio*.h`, `iasiodrv.h`, …), because their licence differs.
- **Steinberg ASIO SDK – not included.** ASIO support is optional and off by default. To enable it, download the
  ASIO SDK yourself and configure with `-DAETHER_ASIO_SDK_DIR=<path>`. Since version 2.3.3 Steinberg offers the
  SDK under GPLv3 as an alternative to its proprietary licence; a build that includes ASIO must be distributed
  under the GPLv3 option and must follow Steinberg's trademark and logo guidelines. Nothing proprietary is
  compiled in by default, so the default build is fully redistributable under GPL-3.0-or-later.
- **WASAPI** support does not need any SDK beyond the Windows headers shipped with MSVC or MinGW-w64.

## Not used

No FFTW (GPL, would have been compatible but is not needed), no Intel IPP/MKL, no proprietary codecs, and no
network services are contacted by AETHER.
