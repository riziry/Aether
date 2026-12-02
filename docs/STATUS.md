# Status

State of AETHER 0.1.0 against the 20 modules of the project brief. "Verified" says how: **unit** (analytic unit
tests), **integration** (end-to-end through the engine with the virtual loopback cable), **hardware** (run against
the real devices of the development machine), **UI** (rendered and checked in offscreen screenshots driven by real
engine data). Buttons were not clicked by an automated driver; every control is wired to the engine call named on
it, but interactive click-through testing is still to be done.

Test suite: 52 test cases, 17,904 assertions, all passing (`ctest`, MinGW-w64 GCC 15.1, Qt 6.12.1).

## Modules

| # | Module | State | Verified | Not done / limits |
|---|---|---|---|---|
| 1 | Real-time spectrum analyser | Any number of engines; FFT 128–131072; 10 windows; overlap 0–87.5 %; None/FIFO (frames or seconds)/Exponential/Infinite averaging; Z/A/C weighting; narrowband or 1/1–1/48-octave bands with under-resolved flags; peak hold with decay; THD/THD+N; calibrated dB SPL; broadband Z/A/C; cursor, zoom, pan; capture/compare | unit, integration, UI | No custom-weighting editor in the UI (engine + session support it); line and band of one engine cannot be shown together (use two engines); axis ranges set by zoom/pan only |
| 2 | Spectrograph | Live scrolling, 4 palettes incl. grayscale, top/range, history depth, pause | integration, UI | Cannot scroll back through history; no banded spectrograph; time resolution follows the FFT frame rate |
| 3 | Transfer function | H1 with vector averaging, polar averaging, coherence, MTW and fixed FFT, delay compensation (integer + fractional), polarity, 1/48–1/1-octave smoothing (applied after delay rotation), coherence blanking, magnitude/phase/coherence/group delay/live IR, levels, live multi-engine averaging (5 types), synchronised frames, delay finder with confidence, band filter, tracking, stable auto-stop, history, comparison | unit, integration (gain/delay/coherence through the real engine), UI | No plot time-offset control; AES75 (M-noise) workflow not implemented; ASRC between unrelated device clocks not implemented (drift is measured and followed by delay tracking) |
| 4 | Live impulse response | From the longest TF window, t = 0 after compensation | integration, UI | |
| 5 | Impulse-response analysis | Dual-channel, single-channel log sweep, periodic pseudo-random noise, WAV import/export; linear/log IR, ETC with reflections, Schroeder curves, FFT or frequency-dependent-window response, spectrogram, per-band histogram, all-bands table; onset, propagation delay, distance, Lundeby noise floor/truncation, EDT/T20/T30/RT60, C35/C50/C80/Cte, D50, Ts, INR, curvature; octave and 1/3-octave; STI, STIPA, CIS, ALcons with noise and masking corrections | unit (analytic decays), integration (dual-channel through the cable), UI | One measurement at a time; no averaging of several IR traces; no arbitrary custom band-pass; direct (signal-based) STIPA not implemented; single-channel results include system latency |
| 6 | SPL monitoring | Multiple meters; LAF/LAS/LCF/LCS/LZF/LZS, peaks A/C/Z, max/min, sliding Leq 1 s–24 h, total Leq, octave Leq, C−A, L10/L50/L90, OSHA and NIOSH dose/TWA/projection; thresholds with traffic lights; grid, floating window; calibration gating (dBFS when uncalibrated) | unit, integration, UI | |
| 7 | SPL logging and reporting | Per-meter logs at 1 s–15 min intervals, notes, automatic alarm/warning entries, SHA-256 hash chain with verification, CSV/JSON/PDF export, LAN web viewer, location compensation shown everywhere | unit (tamper detection), UI | The UI charts the current session's intervals; browsing a stored log is via export or the REST API |
| 8 | Signal generator | Sine, dual sine, white, pink, red, custom-slope random, pseudo-random pink/white, band-limited pink ("SMPTE-style"), speech-weighted, linear and log sweeps, WAV/AIFF multi-file and multi-channel playback; level, per-channel trim, routing, mono/multi-mono/file modes, band-limiting, fade-in, 10 named presets, level steps, internal-reference loopback routing; safety interlocks and emergency stop | unit (spectra, levels), integration (emergency stop yields true silence), UI | The UI drives one generator (the engine supports several on several devices); "SMPTE-style" noise is not the normative ST 2095-1 sequence |
| 9 | Audio device management | WASAPI shared/exclusive/loopback enumeration with exclusive-mode rate/format probing, latency, periods; RtAudio DirectSound; file, memory, null and virtual-cable devices; independent inputs/outputs; meters; stream health (glitches, dropouts, clock ppm); automatic reconnection; session sample rate | hardware: enumeration, WASAPI shared capture (mic, level-only), shared and exclusive (96 kHz, 24-bit, 480-frame) render with silent output, clock estimates | Physical unplug/replug and Windows format changes not exercised; DirectSound streaming and ASIO untested; exclusive-mode capture untested (avoided taking the microphone exclusively) |
| 10 | Calibration | Calibrator (with tone-frequency check), sensitivity, manual; verification with tolerance; history in the library; per-channel key persistence | unit (offset maths), UI | |
| 11 | Measurement configurations | Engine configurations saved/restored with sessions (channels by key) | integration (session round trip) | No separate library of named configurations outside sessions |
| 12 | Capture and trace management | Capture/capture all, rename, show/hide, reorder, delete, duplicate, colour, folders, notes, info, 5-type averaging, CSV/TXT export/import | unit, UI | |
| 13 | Target curves | 5 built-ins, import/export, from trace, offset alignment, tolerance window, compliance % | unit, UI | |
| 14 | Data library | SQLite index and search of sessions and traces, calibration history, SPL logs | unit | |
| 15 | Graph visualisation | Scene-graph plots (MSAA), log/linear axes, zoom/pan, cursor readouts, bars, tolerance bands, phase wrap breaks | UI | No second/delta cursor or markers; no image export of graphs |
| 16 | Multi-window workspace | Every page can open in additional windows; floating SPL meter window | UI | Window layout is not saved in sessions |
| 17 | Remote monitoring | LAN web viewer over WebSocket (4 updates/s), localhost by default, access token | build only | Not exercised from a second device |
| 18 | Network API | REST: status, SPL, channels, logs, log records; emergency stop; WebSocket stream | build only | Read-only by design (no remote configuration writes) |
| 19 | Automation and timers | Periodic auto-capture (RTA/TF, N times or unlimited), scheduled SPL logging (start delay, duration) | UI | No scripting/macros |
| 20 | Session management | New, open, save, save as, session folders, autosave every minute, crash recovery | integration (round trip) | |

## Engineering requirements

| Requirement | State |
|---|---|
| C++23, CMake, Ninja, Qt 6/QML | Yes (CMake presets for MSVC and MinGW) |
| MSVC 2022 | Presets and warning flags included, **not built** on this machine (no MSVC installed). MinGW-w64 GCC 15.1 is the verified toolchain. |
| Lock-free audio path, no allocation/locks/I/O in callbacks | Yes: SPSC rings, preallocated buffers, voices installed and retired through queues |
| Dropout, underrun, clipping, latency, clock monitoring | Yes (WASAPI discontinuity flags, render underruns, ring overflows, clip counters, QPC-based rate estimate) |
| Replaceable FFT backend | KissFFT (default) and a built-in radix-2 backend, switchable at run time |
| Independent DSP library | `aether_dsp` has no UI or OS dependencies |
| Licence manifest | `THIRD_PARTY_LICENSES.md` |
