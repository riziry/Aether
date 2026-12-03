# <img src="assets/logo/aether-128.png" width="44" align="top" alt=""> AETHER

Open-source acoustic measurement and analysis for Windows, for live-sound system tuning, room acoustics and
noise monitoring.

- **Real-time analysis:** spectrum analyser (RTA) and spectrograph.
- **Transfer function:** dual-channel, fixed FFT or multi-time-window, with source alignment tools.
- **Impulse response:** ISO 3382 room parameters and STI/STIPA.
- **SPL:** calibrated monitoring with tamper-evident logs.
- **Signal generator:** multi-output, with safety interlocks.
- **Remote monitoring:** LAN web viewer and REST API.

> [!IMPORTANT]
> AETHER implements published measurement methods (IEC 61672-1, IEC 61260-1, ISO 3382-1/-2, IEC 60268-16) as
> technical references. It is **not** a certified instrument: software calibration does not make a measurement
> chain class 1 or class 2. See [docs/CALIBRATION.md](docs/CALIBRATION.md).

**Status:** version 1.0.0. Verified with simulated and recorded signals and on the development machine's own audio
hardware. It has not yet been validated against a calibrated measurement chain or a real PA system. What works,
how it was verified, and what is missing: [docs/STATUS.md](docs/STATUS.md).

![AETHER transfer function page: a subwoofer aligned to a main, with the predicted sum](docs/images/align.jpg)

**New to measurement?** Start with the [user guide and tutorials](docs/guide/index.html), in English and Indonesian.
It also opens from the app (*Guide* in the toolbar, or `F1`). On GitHub the link shows the page's source: open the
file from a local copy, or use the app.

## Contents

- [Download and install](#download-and-install)
- [Screenshots](#screenshots)
- [Features](#features)
- [Building](#building)
- [Getting started](#getting-started)
- [Workflows](#workflows)
- [Command line](#command-line)
- [Testing](#testing)
- [Documentation](#documentation)
- [Licence](#licence)

## Download and install

1. Download `AETHER-Setup-1.0.0.exe` from the [releases page](https://github.com/riziry/Aether/releases).
2. Double-click it and follow the wizard: *Next*, accept the license, *Next*, *Install*, *Finish*.
   - It installs for your Windows user, in `%LOCALAPPDATA%\Programs\AETHER`. No administrator rights are needed.
   - It adds AETHER to the Start menu and, optionally, the desktop.
   - The wizard is in Indonesian when Windows is set to Indonesian, otherwise in English.
3. **"Windows protected your PC":** the installer is not code-signed yet, so SmartScreen may warn on first run.
   Click *More info*, then *Run anyway*.

To remove AETHER, use *Settings > Apps > AETHER > Uninstall*. Your sessions, traces and logs in
`%LOCALAPPDATA%\AETHER` are kept.

For IT deployment, the installer also runs silently:
- `AETHER-Setup-1.0.0.exe /S [/D=<folder>] [/NODESKTOP] [/NOSTARTMENU]` installs;
- `"<folder>\uninstall.exe" /S` uninstalls.

To build the installer yourself:

```powershell
installer\build-installer.ps1 -QtBin C:\Qt\6.12.1\mingw_64\bin -MinGWBin C:\Qt\Tools\mingw1510_64\bin
```

It creates `dist\v1.0.0\AETHER-Setup-1.0.0.exe` and a SHA-256 checksum file.

## Screenshots

Made with the built-in virtual test cable and synthetic demo data (`--test-cable`, `--demo-*`, `--shot`), not with
real loudspeakers.

| | |
|---|---|
| ![RTA](docs/images/rta.jpg) **RTA:** narrowband or banded spectrum, calibrated levels | ![Spectrograph](docs/images/spectrograph.jpg) **Spectrograph:** the spectrum over time |
| ![Transfer function](docs/images/tf.jpg) **Transfer function:** magnitude, phase, coherence, live IR | ![EQ suggestion](docs/images/eq.jpg) **EQ suggestion:** measured, target and predicted result |
| ![Ring-out](docs/images/ringout.jpg) **Ring-out:** feedback candidates with note and persistence | ![Line check](docs/images/generator.jpg) **Line check:** each output in turn |
| ![SPL](docs/images/spl.jpg) **SPL meters:** calibration status, alarms, logging | ![Impulse response](docs/images/ir.jpg) **Impulse response:** reflections, decay, STI |

## Features

| Area | Highlights |
|---|---|
| **Spectrum (RTA)** | FFT 128–131072 points, 10 windows, narrowband or 1/1–1/48-octave bands, Z/A/C weighting. Peak hold, THD/THD+N and tone level. 25 updates/s at any FFT size. **Ring-out finder** for feedback frequencies, with note names and persistence |
| **Spectrograph** | Live scrolling, 4 palettes, adjustable range and history |
| **Transfer function** | H1 with coherence; multi-time-window or fixed FFT; delay finder with tracking; smoothing. Job presets (mains, subwoofer, fill, delay tower, room LF). Low-coherence warnings. Clock-drift compensation across two devices |
| **Alignment** | Delay, gain and polarity offsets on captured traces. A common time base for traces captured with different delays. *Find alignment* for sub/main, fill/main and delay/main. Predicted sum and A/B difference. Unwrapped phase |
| **Impulse response** | Dual-channel, log sweep or periodic pseudo-random noise. ETC with reflections, Schroeder curves, EDT/T20/T30/RT60 with ISO 3382 range checks, clarity, D50, STI/STIPA |
| **SPL** | LAF/LAS/LCF/LZF and others, true peak, Leq up to 24 h, L10/L50/L90, OSHA/NIOSH dose. Logs with a SHA-256 hash chain, an in-app log viewer, and CSV/JSON/PDF reports |
| **Generator** | Sine, noise (white, pink and others), sweeps, file playback. Routing and trims. Fade-in, a safety level limit, and an emergency stop. **Line check**: plays each output in turn |
| **Data** | Sessions, a trace and target library (SQLite), target curves with tolerance, **EQ suggestion** against a target, averaging, CSV import/export, PNG export of every plot |
| **Remote** | LAN web viewer over WebSocket; read-only REST API |

## Building

Requirements:
- CMake ≥ 3.25, Ninja, and a C++23 compiler.
- Qt ≥ 6.5 with Qt Quick, Qt WebSockets and Qt HTTP Server, for the application.

**MinGW-w64.** This toolchain is used to develop and verify the tree:

```bat
set AETHER_QT_MINGW=C:\Qt\6.12.1\mingw_64
set PATH=C:\Qt\Tools\mingw1510_64\bin;C:\Qt\Tools\Ninja;%PATH%
cmake --preset mingw-release
cmake --build --preset mingw-release
ctest --preset mingw-release
```

**MSVC 2022.** Presets are included but have not been built yet. From an *x64 Native Tools* prompt:

```bat
set AETHER_QT_MSVC=C:\Qt\6.12.1\msvc2022_64
cmake --preset msvc-release
cmake --build --preset msvc-release
ctest --preset msvc-release
```

Options:
- `cmake --preset core-only` builds the libraries, `aether-cli` and the tests without Qt.
- `-DAETHER_ASIO_SDK_DIR=<Steinberg ASIO SDK>` enables ASIO; see the licence notes.
- `-DAETHER_WITH_RTAUDIO=OFF` builds without RtAudio.
- Machine-specific paths belong in your own `CMakeUserPresets.json`, which git ignores.

To run `build/<preset>/bin/Aether.exe` outside the build environment, copy the Qt runtime next to it:

```powershell
scripts\deploy.ps1 -QtBin C:\Qt\6.12.1\mingw_64\bin
```

## Getting started

1. **Audio Devices:** open an input, and an output if you need the generator. The first device sets the session
   sample rate, and all devices must run at that rate. WASAPI shared mode works out of the box; exclusive mode gives
   bit-exact, low-latency streams.
2. **Calibration:** fit an acoustic calibrator, then *Measure* and *Apply*. Uncalibrated inputs are shown in dBFS only.
3. **Measure:** add RTA, transfer-function or SPL engines for any input channels. *Capture* (`Space`) stores a trace.
   Traces are managed on the *Traces, Targets & Library* page and in the TF page's *Captured traces* panel.
4. **Signal Generator:** it always starts switched off, at −30 dBFS. Choose the output and channels first; *Enable
   output* fades in.
   - **EMERGENCY STOP** (toolbar, `Ctrl+Shift+M`, `Pause`, `F12`, or remotely) mutes every output within about 2 ms.
   - A generator whose output device is lost stays off when the device returns.
5. **Remote & API:** start the server to watch SPL meters from a phone on the LAN, or to query the REST API.

### Trust indicators

A trace or meter that is not live says so:

| Indicator | Meaning |
|---|---|
| *NO DATA* | The input device is lost, or no audio is arriving. The trace is frozen, drawn faint and dashed |
| *REFERENCE LOST* / *MEASUREMENT LOST* | A transfer-function input is below the signal gate (−90 dBFS by default). Averaging pauses and keeps the last valid data |
| *LOW COHERENCE* (amber) | Coherence has been below 60 % for 3 s. It names a delay mismatch when the delay finder disagrees. Captures made in this state carry a quality note |

SPL logs record input outages as events, and reports state their coverage. When reference and measurement come
from different devices, AETHER measures the clock drift and compensates it frame by frame.

### Sessions and recovery

A session is a folder (`*.aether`) holding `session.json` and impulse responses as WAV files.
- **Workspace copy:** the workspace is copied every minute and on exit to `%LOCALAPPDATA%\AETHER\recovery`. The last
  five copies are kept.
- **Restore on start:** a normal start restores the last workspace with every generator off. Turn this off in
  Settings, or start with `--no-restore`.
- **After a crash:** AETHER asks before restoring.

### Keyboard

| Key | Action | | Key | Action |
|---|---|---|---|---|
| `Space` | Capture | | `F` | Find delay |
| `Shift+Space` | Capture all | | `T` | Delay tracking on/off |
| `R` | Reset averages | | `Alt+1` … `Alt+0` | Switch page |
| `Ctrl+S` | Save | | `F1` | Show all keys |

## Workflows

### Aligning two sources

Use this for sub to main, fill to main, or delay to main, on the Transfer Function page.

1. Choose the job's preset. Measure each source alone at the same microphone position, against the same reference,
   and capture each one.
2. In *Align two sources*, pick A (the reference source), B, the job and the crossover frequency, then press *Find
   alignment*. AETHER reports:
   - the delay and polarity that give the best sum over the crossover band;
   - how close that sum comes to a perfect in-phase sum;
   - the next-best solution, about one period away.
3. *Apply to B* draws the offset on B's trace.
   - *Predicted sum* adds the expected combined response as a new trace; *Difference A/B* adds the level and phase
     difference.
   - Traces captured with different delay compensation are compared on a common time base.
   - The *unwrapped* phase view shows the slopes through the crossover, and draws each source only where it has
     signal.
4. Enter the delay and polarity in the processor, then measure both sources together. The prediction is not a
   measurement.

### Line check before the show

On the Signal Generator page, set a safe level, then press *Check routed outputs* or *All outputs* under *Line check*:
- the generator plays on one output at a time, for the chosen number of seconds per output;
- *NOW: Out N* shows which line should be sounding, so you can walk the system and listen;
- *Stop*, the emergency stop, or a lost device ends the check at once;
- it always ends with the generator off and your routing restored.

### Ringing out monitors

Turn on *find feedback peaks* in the RTA's *Ring-out* panel and raise the gain slowly. The list shows narrow peaks
that stand above their ±1/3-octave surroundings, with:
- the frequency and the nearest note, which helps when the ring is heard before it is seen;
- how far the peak stands out;
- how long it has been there. A peak in **red** has stayed for 2 s or more: a likely feedback frequency to notch.

Use narrowband with a 16K or larger FFT for exact frequencies.

### EQ suggestion

Capture the system response, then on the *Traces, Targets & Library* page select the trace and a target curve and
press *Suggest EQ*. AETHER first aligns the target to the trace's level, then proposes parametric bands (frequency,
gain, Q) from the 1/6-octave-smoothed deviation:
- **Cuts first.** Boosts are small (3 dB by default) and only for broad dips.
- **Cancellations are left alone.** Narrow dips are listed separately, because EQ cannot fill them: move the
  microphone, or fix the reflection or the alignment.
- **Prediction.** A *+ suggested EQ* trace shows the predicted result.

The bands can be selected and copied into the processor. Then measure again: the prediction is not a measurement.

### Tone checks

Turn on *harmonic analysis* in the RTA. The readout then shows:
- **THD and THD+N:** computed on a low-leakage spectrum, so a clean tone reads about 0.005 % whatever the display
  window.
- **Tone level:** it does not depend on where the tone falls between FFT bins. A single Hann-window line can read up
  to 1.4 dB low.

### RTA resolution and response time

A larger FFT resolves lower frequencies, but each spectrum then covers a longer stretch of signal. That stretch is
shown as *window* in the readout: 341 ms at 16K, 1.4 s at 64K, both at 48 kHz. The display still updates 25 times a
second, but a change in the signal takes about one window to show fully. For a fast response, use 4K–8K with
1/3- or 1/6-octave banding.

### Reviewing SPL logs

*View* on a stored log shows:
- its summary and coverage;
- the hash-chain check;
- its events;
- an LAeq/LAFmax chart, with gaps where the input was lost.

## Command line

```text
aether-cli devices --detailed                          list devices and exclusive-mode capabilities
aether-cli monitor --seconds 5                         live input levels (nothing is recorded)
aether-cli output-test --exclusive --rate 96000 --buffer 480   silent output stream test
aether-cli rta file.wav --bands 3
aether-cli tf file.wav --ref 0 --meas 1 --mtw --csv tf.csv
aether-cli delay file.wav --ref 0 --meas 1
aether-cli ir room.wav --bands 1 --speech 60 --noise 45,42,40,38,35,30,25
aether-cli spl show.wav --cal-offset 120.3
aether-cli generate pink --seconds 30 --level -20 --out pink.wav
aether-cli log-verify %LOCALAPPDATA%\AETHER\library.db
```

## Testing

`ctest` runs the Catch2 suite: analytic unit tests, and end-to-end tests through a virtual loopback cable in real
time.

`aether-audit [scenario]` (`tools/field_audit.cpp`) runs simulated field scenarios with known answers, for example
`aether-audit S18 120` for a two-hour soak. The results are in [docs/FIELD_AUDIT.md](docs/FIELD_AUDIT.md) and
[docs/FIELD_AUDIT_ROUND2.md](docs/FIELD_AUDIT_ROUND2.md).

### Test aids in the application

`Aether.exe --test-cable` adds a virtual device, *AETHER test cable*. Whatever is played to its output channel 1
returns on input 1 directly, and on input 2 through a known test network: band-pass, 1.5 ms delay, and a −10 dB
reflection at +5 ms. In these modes:
- nothing is played through real hardware;
- AETHER keeps its own workspace copy (`recovery-test`) and library (`library-test.db`);
- your settings and presets are not changed.

| Option | Effect |
|---|---|
| `--demo-script` | Open the cable and start one engine of each kind |
| `--demo-fault kind@N` | After N s: `unplug` removes the cable; `flap` removes it for 3 s; `refcut` silences the reference; `misdelay` sets a wrong 60 ms delay |
| `--demo-cal <dB>` | Apply a manual calibration to input 2 |
| `--demo-log` | Record a short SPL log and open it in the log viewer |
| `--demo-tone <Hz>` | Play a sine instead of pink noise; RTA with harmonic analysis on input 1 |
| `--demo-preset <name>` | Apply a TF preset to the demo engine |
| `--demo-capture <s>` | Capture the demo TF engine after that many seconds and log any quality warning |
| `--demo-align` | Load a synthetic main and sub capture, with a realistic noise floor, and align them |
| `--demo-diff` | With `--demo-align`: add the A/B difference instead of the predicted sum |
| `--demo-unwrap` | Show the TF phase unwrapped |
| `--demo-ring` | Turn on the RTA ring-out finder (for example with `--demo-tone`) |
| `--demo-eq` | Load a synthetic system response with known problems and run *Suggest EQ* against the −1 dB/octave target |
| `--demo-linecheck` | With `--demo-script`: run a line check over the cable's outputs |
| `--shot page:file.png[,...]` | Render pages offscreen to PNG files and exit |
| `--extract-guide` | Write the built-in guide to the data folder, print its path and exit |

## Documentation

| Document | Contents |
|---|---|
| [docs/guide/index.html](docs/guide/index.html) | User guide and tutorials, English and Indonesian (also built into the app) |
| [docs/STATUS.md](docs/STATUS.md) | Feature matrix: what is implemented, how it was verified, known limits |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Modules, threads, data flow |
| [docs/DSP.md](docs/DSP.md) | Signal-processing methods and their verification |
| [docs/CALIBRATION.md](docs/CALIBRATION.md) | Calibration methods and what they do and do not guarantee |
| [docs/FIELD_AUDIT.md](docs/FIELD_AUDIT.md), [round 2](docs/FIELD_AUDIT_ROUND2.md) | Field-use audits: defects found, fixes and retests |

Source layout:

```text
src/dsp      aether_dsp     signal processing (no UI, no OS dependencies)
src/audio    aether_audio   WASAPI (shared/exclusive/loopback), RtAudio (DirectSound/ASIO), file and virtual devices
src/engine   aether_engine  analysis thread, measurement engines, generator output mixer, IR measurement jobs
src/data     aether_data    sessions, traces, targets, SQLite library, tamper-evident SPL logs
src/cli      aether-cli     automation and offline analysis
src/app      Aether.exe     Qt Quick application, REST/WebSocket server, LAN web viewer
tests        aether_tests   Catch2 unit and integration tests
tools        aether-audit   simulated field-audit scenarios
```

## Licence

GPL-3.0-or-later; see [LICENSE](LICENSE). Third-party components and their licences are listed in
[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
