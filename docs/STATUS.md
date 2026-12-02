# Status

State of AETHER 0.1.0 against the 20 modules of the project brief. "Verified" says how: **unit** (analytic unit
tests), **integration** (end-to-end through the engine with the virtual loopback cable), **hardware** (run against
the real devices of the development machine), **UI** (rendered and checked in offscreen screenshots driven by real
engine data). Buttons were not clicked by an automated driver; every control is wired to the engine call named on
it, but interactive click-through testing is still to be done.

Test suite: 67 test cases, all passing (`ctest`, MinGW-w64 GCC 15.1, Qt 6.12.1). Fifteen of them are regression
tests for the two field audits (`tests/test_field_audit.cpp`). The audits themselves, with simulated scenarios and
before/after results, are in [FIELD_AUDIT.md](FIELD_AUDIT.md) (round 1) and
[FIELD_AUDIT_ROUND2.md](FIELD_AUDIT_ROUND2.md) (round 2).

**Signal integrity:**
- Measurement pages show *NO DATA*, *REFERENCE LOST* or *MEASUREMENT LOST* banners, and frozen traces are drawn faint
  and dashed.
- SPL meters show *NO INPUT* or *NO DATA* and stop alarm evaluation.
- SPL logs record input outages, and reports state the coverage.
- Generators are muted when their output device is lost.
- The last workspace is restored on start, with generators off.

## Modules

| # | Module | State | Verified | Not done / limits |
|---|---|---|---|---|
| 1 | Real-time spectrum analyser | Any number of engines; FFT 128–131072; 10 windows; overlap 0–87.5 %; None/FIFO (frames or seconds)/Exponential/Infinite averaging; Z/A/C weighting; narrowband or 1/1–1/48-octave bands with under-resolved flags; peak hold with decay; THD/THD+N; calibrated dB SPL; broadband Z/A/C; cursor, zoom, pan; capture/compare; *NO DATA* banner and dashed trace when the input stops | unit, integration, UI | No custom-weighting editor in the UI (engine + session support it); line and band of one engine cannot be shown together (use two engines); axis ranges set by zoom/pan only |
| 2 | Spectrograph | Live scrolling, 4 palettes incl. grayscale, top/range, history depth, pause | integration, UI | Cannot scroll back through history; no banded spectrograph; time resolution follows the FFT frame rate |
| 3 | Transfer function | H1 with vector averaging (cross- and auto-spectra always averaged over the same frames), polar averaging, coherence, MTW and fixed FFT, delay compensation (integer + fractional), polarity, 1/48–1/1-octave smoothing (applied after delay rotation), coherence blanking, magnitude/phase (wrapped or unwrapped)/coherence/group delay/live IR, levels, live multi-engine averaging (5 types), synchronised frames, delay finder with confidence, band/range settings and presets (full range, subwoofer, long throw), tracking, stable auto-stop, history, comparison; six built-in job presets (mains, subwoofer, front fill, delay tower, room LF, quick look) plus user presets kept across sessions; signal gate (quarter-frame, default −90 dBFS) with *reference lost*/*measurement lost*/*stale* flags and banners; amber *LOW COHERENCE* banner (below 60 % for 3 s, naming a delay mismatch when the finder disagrees) and a quality note on low-coherence captures; cross-device clock drift estimated from the delay trend and compensated per frame; **alignment toolkit** on the TF page: captured-traces panel, common time base for traces captured with different delays, delay/gain/polarity offsets, *Find alignment* (delay and polarity over a crossover band, efficiency against a perfect sum, next-best solution), predicted sum and difference traces | unit (incl. exact alignment, FIFO layout at 48 and 192 kHz, unwrapping with out-of-band noise), integration (gain/delay/coherence, reference loss, device loss, +50 ppm drift through the real engine), UI | AES75 (M-noise) workflow not implemented; drift compensation needs ~8 s of steady excitation, restarts (find the delay again) after a device reconnects, and is not applied to IR measurements across devices; live curves are not moved onto the traces' common time base, so compare a live curve with a trace captured at the same delay compensation; preset clicks and the capture quality note not exercised interactively |
| 4 | Live impulse response | From the longest TF window, t = 0 after compensation | integration, UI | |
| 5 | Impulse-response analysis | Dual-channel, single-channel log sweep, periodic pseudo-random noise, WAV import/export; linear/log IR, ETC with reflections (each must stand 12 dB above the local ETC on both sides, so diffuse-tail peaks are not listed), Schroeder curves, FFT or frequency-dependent-window response, spectrogram, per-band histogram, all-bands table; onset, propagation delay, distance, Lundeby noise floor/truncation, EDT/T20/T30/RT60, C35/C50/C80/Cte, D50, Ts, INR, curvature; ISO 3382 dynamic-range flags (EDT/T20/T30 need INR ≥ 20/35/45 dB; RT60 prefers a compliant fit; flags in table, CSV, CLI); octave and 1/3-octave; STI, STIPA, CIS, ALcons with noise and masking corrections | unit (analytic decays, INR rule), integration (dual-channel through the cable), UI | One measurement at a time; no averaging of several IR traces; no arbitrary custom band-pass; direct (signal-based) STIPA not implemented; single-channel results include system latency |
| 6 | SPL monitoring | Multiple meters; LAF/LAS/LCF/LCS/LZF/LZS, true (4× oversampled) peaks A/C/Z, max/min, sliding Leq 1 s–24 h, total Leq, octave Leq, C−A, L10/L50/L90, OSHA and NIOSH dose/TWA/projection; thresholds with traffic lights; grid, floating window; calibration gating (dBFS when uncalibrated); calibration method and date on each meter; *NO INPUT*/*NO DATA* with greyed values when the input stops | unit, integration (device loss), UI | |
| 7 | SPL logging and reporting | Per-meter logs at 1 s–15 min intervals, notes, automatic alarm/warning entries, input-lost/input-restored events with gap length, partial intervals at an outage, coverage in the PDF report, SHA-256 hash chain with verification, CSV/JSON/PDF export, LAN web viewer, location compensation shown everywhere; stored-log viewer (summary, coverage, hash-chain check, events, LAeq/LAFmax chart with gaps at outages); log list in local time | unit (tamper detection), integration (3 s outage through the engine), UI (stored log with an outage) | |
| 8 | Signal generator | Sine, dual sine, white, pink, red, custom-slope random, pseudo-random pink/white, band-limited pink ("SMPTE-style"), speech-weighted, linear and log sweeps, WAV/AIFF multi-file and multi-channel playback; level, per-channel trim, routing, mono/multi-mono/file modes, band-limiting, fade-in, 10 built-in presets plus user presets kept across sessions (a session can add its own), level steps, internal-reference loopback routing; safety interlocks and emergency stop; muted when its output device is lost (stays off after reconnection) | unit (spectra, levels, partial settings updates), integration (emergency stop and device loss yield true silence), UI | The UI drives one generator (the engine supports several on several devices); "SMPTE-style" noise is not the normative ST 2095-1 sequence |
| 9 | Audio device management | WASAPI shared/exclusive/loopback enumeration with exclusive-mode rate/format probing, latency, periods; RtAudio DirectSound; file, memory, null and virtual-cable devices; independent inputs/outputs; meters; stream health (glitches, dropouts, clock ppm); automatic reconnection; device list refreshes on hot-plug events and shows when and why it was last updated; channels of a lost device read LOST; session sample rate | hardware: enumeration, WASAPI shared capture (mic, level-only), shared and exclusive (96 kHz, 24-bit, 480-frame) render with silent output, clock estimates; simulated: device loss and recovery of inputs and outputs (virtual cable unplug) | Physical unplug/replug and Windows format changes not exercised on real hardware; DirectSound streaming and ASIO untested; exclusive-mode capture untested (avoided taking the microphone exclusively) |
| 10 | Calibration | Calibrator (with tone-frequency check), sensitivity, manual; verification with tolerance; history in the library; per-channel key persistence; restored with the workspace on start; method and date shown on SPL meters | unit (offset maths), UI | Not exercised with a real calibrator |
| 11 | Measurement configurations | Engine configurations saved/restored with sessions (channels by key); TF job presets (six built-in, user presets kept across sessions) | integration (session round trip), UI | No RTA presets; no library of whole multi-engine set-ups outside sessions |
| 12 | Capture and trace management | Capture/capture all, rename, show/hide, reorder, delete, duplicate, colour, folders, notes, info, 5-type averaging, CSV/TXT export/import; captured-traces panel on the TF page; alignment offsets saved with each trace | unit, UI | |
| 13 | Target curves | 5 built-ins, import/export, from trace, offset alignment, tolerance window, compliance % | unit, UI | |
| 14 | Data library | SQLite index and search of sessions and traces, calibration history, SPL logs | unit | |
| 15 | Graph visualisation | Scene-graph plots (MSAA), log/linear axes, zoom/pan, cursor readouts, bars, tolerance bands, phase wrap breaks or unwrapped phase (drawn only where a source has signal); PNG export of any plot | UI | No second/delta cursor or markers; the PNG save dialog was not exercised interactively |
| 16 | Multi-window workspace | Every page can open in additional windows; floating SPL meter window | UI | Window layout is not saved in sessions |
| 17 | Remote monitoring | LAN web viewer over WebSocket (4 updates/s), localhost by default, access token | build only | Not exercised from a second device |
| 18 | Network API | REST: status, SPL, channels, logs, log records; emergency stop; WebSocket stream | build only | Read-only by design (no remote configuration writes) |
| 19 | Automation and timers | Periodic auto-capture (RTA/TF, N times or unlimited), scheduled SPL logging (start delay, duration) | UI | No scripting/macros |
| 20 | Session management | New, open, save, save as, session folders, autosave every minute (written on a worker thread) and on exit, crash recovery (asks), last workspace restored on a normal start (generators off; setting and `--no-restore`), last five workspace copies kept, test modes use a separate copy | integration (round trip) | No save prompt on close (the workspace is restored instead) |
| — | Workflow | Keyboard: Space capture, Shift+Space capture all, R reset averages, F find delay, T tracking, Alt+1…0 pages, F1 key list; capture names in local time | UI | No user-defined key bindings |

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
