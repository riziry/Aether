# Architecture

## Layers

```
 Aether.exe (Qt Quick)      aether-cli              tests
   controllers, PlotView,      offline analysis,       Catch2
   SpectrogramView, QML,       device tests
   REST/WebSocket server
            │                       │
            ▼                       ▼
 aether_data   sessions (JSON), traces, targets, SQLite library, SPL log hash chain
            │
            ▼
 aether_engine  AudioEngine: device sessions, channel histories, analysis thread,
                measurement engines, generator output mixer, IR measurement jobs
            │                          │
            ▼                          ▼
 aether_audio  WASAPI · RtAudio ·     aether_dsp   FFT backends, windows, bands, weighting,
               file/virtual devices,               averaging, TF/MTW, delay, IR/ISO 3382, STI,
               WAV/AIFF, ring buffers              SPL, generators, resampling
```

`aether_dsp` has no OS or UI dependencies; `aether_audio`, `aether_engine` and `aether_data` have no UI
dependencies (the CLI uses them without Qt). Qt appears only in `src/app`.

## Threads

| Thread | Owner | Work | Rules |
|---|---|---|---|
| Audio input (one per device) | backend | convert to float, write to the session's SPSC ring | no allocation, locks, or I/O; drops whole blocks when the ring is full (counted as overflow) |
| Audio output (one per device) | backend | `OutputMixer::render` | voices are installed through a lock-free command queue; retired voices go back through a second queue and are freed on the analysis thread |
| Analysis (one) | `AudioEngine` | drain rings into per-channel histories, meters, every engine's `process()` | runs every ~4 ms; engines publish immutable results (`ResultSlot`) |
| Delay finder workers | `TransferEngine` | `std::async` per estimate | |
| IR measurement | `IrMeasurement` | capture + analysis | |
| SPL logger | `SplLogger` | SQLite writes | queue fed from the analysis thread |
| WASAPI notifications | backend | `IMMNotificationClient` | events marshalled to the UI thread |
| UI | Qt | 30 Hz tick pulls new results by sequence number | never blocks on audio |

Lock order on the engine side: channel map → generator map (released) → device sessions. The audio threads take
no locks at all.

## Timelines and multiple devices

Each input device writes its channels into histories indexed by absolute sample number. Every (re)started stream
records the system time (QueryPerformanceCounter, the WASAPI timestamp clock) of its first frame; this anchors
its timeline. Channels on one device map 1:1; channels on different devices map through the anchors at the nominal
rate. Independent clocks drift:
- **Clock rate:** the `ClockMonitor` estimates each device's real rate (ppm shown per stream).
- **Transfer functions across clocks:** an engine spanning two timelines (`ProcessContext::sameClock` false)
  estimates the drift from its own delay trend and shifts every frame's reference by the accumulated drift (integer
  plus fractional; see DSP.md).
- **Not implemented:** adaptive resampling between devices.

The generator's internal reference is a continuous tap of each mixer slot (zeros when silent): its index equals
the output device's frame count, so it can serve as the reference of a transfer function ("loopback routing").

## Safety design (generator)

- Generators are created disabled at −30 dBFS; selecting or re-opening a device never starts output; sessions and
  presets never restore an enabled generator.
- Enabling requires an open output device and at least one routed channel, and fades in.
- Levels above the safety limit (default −6 dBFS, raising it needs confirmation) are rejected; increases above 10 dB
  while playing need confirmation; level changes ramp over 50 ms.
- Emergency stop sets an atomic flag checked by every output block: all voices fade to silence in ~2 ms (96
  samples) and every generator is disabled. It is reachable from the toolbar, `Ctrl+Shift+M`, `Pause`, `F12`, the
  REST API and the WebSocket viewer.
- The final mix is hard-limited to ±1.0 and clipped samples are counted and shown.
- **Device loss:** when an output device is lost, its mixer is silenced at once and the analysis thread disables
  every generator on it.
  - **Lock order:** this happens after the device lock is released (generator map → sessions).
  - **Reconnection:** the engine reconnects the stream on its own, but the generators stay off until the operator
    enables them again, with fade-in.

## Signal integrity

Results never look live when they are not:
- **Transfer function:** each result carries *reference lost*, *measurement lost* and *stale* flags and the time of
  its newest frame. A per-frame quarter-level gate keeps silent or dropped-out frames out of the averages.
- **SPL:** readings carry `stale`, `inputConnected` and the data age. The SPL engine turns an input outage into a
  partial interval plus gap start/end records, which the app writes into the hash-chained log.
- **RTA:** staleness is detected by its controller (no new spectrum for 1.5 s, or a disconnected channel).
- **Pages:** show banners, and frozen traces are drawn faint and dashed.

## Data

- **Session**: folder `<name>.aether` with `session.json` (devices, engines with channel *keys*, generator settings,
  presets, traces, targets, calibrations, channel names) and `ir/<id>.wav`. Saved atomically (write + rename).
- **Recovery / workspace**: lock file + autosave every minute and on exit under `%LOCALAPPDATA%\AETHER\recovery`
  (the five previous copies in `previous\`).
  - **Normal start:** restores this workspace, with generators disabled.
  - **After a crash:** the user is asked first.
  - **Test modes** (`--test-cable`, `--shot`) use `recovery-test`.
- **Library** (`%LOCALAPPDATA%\AETHER\library.db`, SQLite WAL): searchable index of sessions and traces,
  calibration and verification history, SPL logs.
- **SPL logs**: each entry (interval records, notes, alarms, start/stop) is hashed with SHA-256 over the previous
  entry's hash and a canonical text of its values; the first entry chains to a hash of the log header. Verification
  recomputes the chain and reports the first modified or missing entry. CSV/JSON/PDF exports include the result.

## Rendering

`PlotView` is a `QQuickItem` building scene-graph geometry from C++ curve data each frame: dense curves are
decimated to min/max per pixel column, lines are drawn as triangle quads, axis labels come from QML using tick
positions computed in C++. 4× MSAA smooths the geometry. `SpectrogramView` keeps a ring-buffer image drawn as two
texture nodes (no per-frame copying) with LUT colour mapping.
