# AETHER

Open-source acoustic measurement and analysis for Windows: real-time spectrum analysis, spectrograph,
dual-channel transfer function (fixed FFT and multi-time-window), live and full impulse-response analysis
(ISO 3382 parameters, STI/STIPA), calibrated SPL monitoring and logging, a multi-output signal generator, and
remote monitoring over the network.

Licence: **GPL-3.0-or-later**. Third-party components: [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
What is implemented, verified, or still missing: [docs/STATUS.md](docs/STATUS.md).

> AETHER implements published measurement methods (IEC 61672-1, IEC 61260-1, ISO 3382-1/-2, IEC 60268-16) as
> technical references. It is **not** a certified instrument; software calibration does not make a measurement
> chain class 1 or class 2. See [docs/CALIBRATION.md](docs/CALIBRATION.md).

## Layout

```
src/dsp      aether_dsp     signal processing (no UI, no OS dependencies)
src/audio    aether_audio   WASAPI (shared/exclusive/loopback), RtAudio (DirectSound/ASIO), file/virtual devices, WAV/AIFF
src/engine   aether_engine  analysis thread, measurement engines, generator output mixer, IR measurement jobs
src/data     aether_data    sessions, traces, targets, SQLite library, tamper-evident SPL logs
src/cli      aether-cli     automation and offline analysis
src/app      Aether.exe     Qt Quick desktop application, REST/WebSocket server, LAN web viewer
tests        aether_tests   Catch2 unit and integration tests
docs         architecture, DSP mathematics, calibration, status
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) and [docs/DSP.md](docs/DSP.md).

## Building

Requirements: CMake ≥ 3.25, Ninja, a C++23 compiler, Qt ≥ 6.5 with Qt Quick, Qt WebSockets and Qt HTTP Server.

**MSVC 2022 (primary toolchain)** — from an *x64 Native Tools* prompt:

```
set AETHER_QT_MSVC=C:\Qt\6.12.1\msvc2022_64
cmake --preset msvc-release
cmake --build --preset msvc-release
ctest --preset msvc-release
```

**MinGW-w64** (the toolchain used to develop and verify this tree):

```
set AETHER_QT_MINGW=C:\Qt\6.12.1\mingw_64
set PATH=C:\Qt\Tools\mingw1510_64\bin;C:\Qt\Tools\Ninja;%PATH%
cmake --preset mingw-release
cmake --build --preset mingw-release
ctest --preset mingw-release
```

Without Qt, `cmake --preset core-only` builds the libraries, `aether-cli` and the tests.
Optional: `-DAETHER_ASIO_SDK_DIR=<Steinberg ASIO SDK>` (see the licence notes), `-DAETHER_WITH_RTAUDIO=OFF`.

To make `build/<preset>/bin` runnable outside the build environment, run `scripts/deploy.ps1` (calls `windeployqt`).

## Using it

1. **Audio Devices**: open an input (and an output for the generator). The first device sets the session sample
   rate; all devices must run at that rate. WASAPI shared mode works out of the box; exclusive mode gives
   bit-exact, low-latency streams.
2. **Calibration**: fit an acoustic calibrator, *Measure*, *Apply*. Uncalibrated inputs are shown in dBFS only.
3. **RTA / Spectrograph / Transfer Function / SPL**: add engines for any input channels; every control on these
   pages drives the running engines directly. *Capture* stores traces; traces and targets are managed on the
   *Traces, Targets & Library* page, and the TF page has its own *Captured traces* panel. The TF page's presets set
   FFT, smoothing, averaging and delay-finder band for a job in one click: *Mains*, *Subwoofer*, *Front fill*,
   *Delay tower*, *Room LF*, *Quick look*. Your own presets, and generator presets, are kept across sessions.
4. **Signal Generator**: always starts switched off at -30 dBFS. Choose the output device and channels first;
   *Enable output* fades in. **EMERGENCY STOP** (toolbar, `Ctrl+Shift+M`, `Pause`, `F12`, or remotely) mutes all
   outputs within about 2 ms. If the output device is lost (unplugged, driver reset) its generators are muted and
   stay off when the device comes back; enable them again deliberately.
5. **Remote & API**: start the server to watch SPL meters from a phone on the LAN or to query the REST API.

**Trust indicators.** A trace or meter that is not live says so in red:
- *NO DATA*: the input device is lost or no audio is arriving.
- *REFERENCE LOST* or *MEASUREMENT LOST*: a transfer-function input is below the signal gate, −90 dBFS by default.
  Averaging pauses, so the trace keeps the last valid data.

An amber *LOW COHERENCE* banner appears when a transfer function stays below 60 % coherence for 3 s. It names a
delay mismatch when the delay finder disagrees with the compensation in use. Low-coherence captures carry a quality
note.

Frozen traces are drawn faint and dashed. SPL logs record input outages as events, and reports state the coverage.
When reference and measurement come from different devices, the TF page shows the clock drift. AETHER measures that
drift and compensates it frame by frame.

**Aligning two sources** (sub to main, fill to main, delay to main), on the TF page:
1. Choose the job's preset. Measure each source alone at the same microphone position, against the same reference,
   and capture each one.
2. In *Align two sources*, pick A (the reference source) and B, the job and the crossover, then *Find alignment*.
   AETHER reports:
   - the delay and polarity that give the best sum over the crossover band;
   - how close that sum comes to a perfect in-phase sum;
   - the next-best solution, about a period away.
3. *Apply to B* draws the offset on B's trace. *Predicted sum* and *Difference A/B* add the expected combined
   response and the level/phase difference as new traces. Traces captured with different delay compensation are
   compared on a common time base. The *unwrapped* phase view shows the slopes through the crossover; it draws
   each source only where it has signal.
4. Enter the delay and polarity in the processor, then measure both sources together: the prediction is not a
   measurement.

**SPL logs** can be reviewed in the app: *View* on a stored log shows its summary, coverage, hash-chain check,
events, and an LAeq/LAFmax chart with gaps where the input was lost. Every plot has a *PNG* button for reports.

**Tone checks:** with *harmonic analysis* on, the RTA readout shows THD, THD+N and the tone's level. The tone level
does not depend on where the tone falls between FFT bins, unlike the spectrum line, which reads up to 1.4 dB low
with a Hann window.

**Keys** (F1 shows them):

| Key | Action |
|---|---|
| `Space` | Capture |
| `Shift+Space` | Capture all |
| `R` | Reset averages |
| `F` | Find delay |
| `T` | Delay tracking on/off |
| `Alt+1` … `Alt+0` | Switch page |
| `Ctrl+S` | Save |

Sessions are folders (`*.aether`) containing `session.json` and impulse responses as WAV files.
- **Workspace copy:** the workspace is copied every minute and on exit to `%LOCALAPPDATA%\AETHER\recovery`; the last
  five copies are kept in `previous\`.
- **Restore on start:** a normal start restores the last workspace: devices, engines, captured traces and
  calibrations, with generators always off. Turn this off in Settings, or start with `--no-restore`.
- **After a crash:** AETHER asks before restoring.

### Command line

```
aether-cli devices --detailed              list devices and exclusive-mode capabilities
aether-cli monitor --seconds 5             live input levels (nothing is recorded)
aether-cli output-test --exclusive --rate 96000 --buffer 480   silent output stream test
aether-cli rta file.wav --bands 3
aether-cli tf file.wav --ref 0 --meas 1 --mtw --csv tf.csv
aether-cli delay file.wav --ref 0 --meas 1
aether-cli ir room.wav --bands 1 --speech 60 --noise 45,42,40,38,35,30,25
aether-cli spl show.wav --cal-offset 120.3
aether-cli generate pink --seconds 30 --level -20 --out pink.wav
aether-cli log-verify %LOCALAPPDATA%\AETHER\library.db
```

### Testing aids

`Aether.exe --test-cable` adds a virtual device, *AETHER test cable*: whatever is played to its output channel 1
returns on input 1 directly and on input 2 through a known test network (band-pass, 1.5 ms delay, -10 dB
reflection at +5 ms).
- `--demo-script` opens it and starts one engine of each kind.
- `--demo-fault kind@N` injects a fault after N seconds:
  - `unplug` removes the cable;
  - `refcut` silences its reference channel;
  - `flap` removes the cable for 3 s;
  - `misdelay` sets a wrong 60 ms delay on the first TF engine.
- `--demo-cal <dB>` applies a manual calibration to the cable's input 2. `--demo-log` records a short SPL log and
  opens it in the stored-log viewer. `--demo-tone <Hz>` plays a sine instead of pink noise and analyses input 1 with
  harmonic analysis. `--demo-preset <name>` applies a TF preset to the demo engine. `--demo-capture <s>` captures
  it after that many seconds and logs any quality warning.
- `--demo-align` loads a synthetic main and sub capture, with a measurement floor like a real capture, and aligns
  them. `--demo-diff` adds the difference A/B instead of the predicted sum. `--demo-unwrap` shows the TF phase
  unwrapped.
- `--shot page:file.png[,...]` renders pages offscreen to PNG files.

Nothing is played through real hardware in these modes. They keep their own workspace copy (`recovery-test`) and
library (`library-test.db`), and they do not change your settings or presets.

`tools/field_audit.cpp` (`aether-audit [scenario]`) runs the simulated field-audit scenarios with known answers. See
[docs/FIELD_AUDIT.md](docs/FIELD_AUDIT.md) and [docs/FIELD_AUDIT_ROUND2.md](docs/FIELD_AUDIT_ROUND2.md).
