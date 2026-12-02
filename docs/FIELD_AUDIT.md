# AETHER 0.1.0 — field audit

Audit date: 2 December 2026. Build: MinGW-w64 GCC 15.1, Qt 6.12.1, Release. Machine: Intel Core i7-13620H
(10 cores / 16 threads), Windows 11 Pro, built-in Realtek audio.

This report is written from the point of view of a live-sound and system engineer who has to decide whether the
tool can be trusted at a gig, in a commissioning job or for a noise-compliance log. It separates what was measured
from what was simulated, read in the code, or not tested at all.

Parts A–H describe AETHER as it was **before** the fixes. The [Fix verification](#fix-verification) section at the
end records what was changed and how each change was retested.

**Round 2** audited the build that came out of this round. It found a critical averaging defect (AUD-17) and
added the alignment toolkit. It is reported in [FIELD_AUDIT_ROUND2.md](FIELD_AUDIT_ROUND2.md).

## How to read this report

| Tag | Meaning |
|---|---|
| **[HW]** | Run on the real audio hardware of the development laptop (Realtek speakers/microphone). |
| **[SIM-E]** | Simulated **through the real engine**: real threads, real-time pacing, real device sessions, using AETHER's virtual cable devices with a known "system under test". |
| **[SIM-O]** | Simulated **offline** through the DSP library with synthetic signals whose answer is known exactly. |
| **[CODE]** | Deterministic behaviour read in the source (file named). |
| **[UNTESTED]** | Not exercised. Listed so nobody mistakes silence for a pass. |

**No physical acoustic measurement was made.** The laptop has no measurement microphone, no calibrator, no PA,
no multichannel interface and no Smaart licence. Nothing was played through the speakers and nothing was recorded.
Every number below that is not tagged [HW] comes from simulation and is a statement about AETHER's software, not
about any loudspeaker or room.

The simulations are reproducible: `tools/field_audit.cpp` builds `aether-audit`; `aether-audit` runs every
scenario, `aether-audit S6` runs one, `aether-audit S18 <minutes>` runs the soak. The raw output of the run used
for this report is in [field_audit/before_fixes.txt](field_audit/before_fixes.txt) and
[field_audit/soak_before_fixes.txt](field_audit/soak_before_fixes.txt). Two test-only hooks were added to the
virtual cable for this audit: *unplug/replug* (behaves like a removed USB device) and *clock offset in ppm* (like an
unsynchronised second interface). They do not affect real devices.

---

## Part A — Executive assessment

**The measurement core is accurate; the system around it is not yet field-safe.**

Where AETHER computes something, it computes it correctly. With known signals, the transfer function matched the
exact answer to 0.000 dB / 0.00° on a loopback through the engine and to 0.03 dB / 0.13° on a three-filter EQ. The
delay finder hit every known delay from 1 ms to 300 ms exactly, including with a −6 dB reflection. Coherence
followed theory, and RTA band flatness was within 0.3 dB in 1/3 octaves. A 10-minute soak with ten engines ran
without a single dropout.

The problems are in what happens when the real world misbehaves: a cable gets pulled, a USB interface drops out,
two devices don't share a clock, or the laptop is closed and reopened. In those situations AETHER currently keeps
showing confident-looking numbers that are no longer true. Several of these failure modes were reproduced through
the engine:

- **Pulled reference cable [SIM-E].** The transfer function keeps a perfect-looking magnitude trace. With Infinite
  or Exponential averaging the trace does not move at all. Nothing says the reference is gone (S6).
- **Lost input device [SIM-E].** The SPL meter keeps displaying its last reading as if it were live. The SPL log
  silently folds a 3 s outage into a "1 s" interval and records no gap (S16).
- **Output device reconnects [SIM-E].** The generator resumes pink noise at full level without fade and without
  anyone pressing a button (S15).
- **Measurement on a second, unsynchronised device [SIM-E].** At a modest 20 ppm clock difference the response
  between 5 and 10 kHz reads 2.3 dB low after 3 s and 5.5 dB low after a minute. Delay tracking does not prevent
  this (S19).
- **Normal close [CODE].** The whole workspace is thrown away: devices, engines, captures and calibration. The copy
  written on exit is never offered and is overwritten a minute into the next run.

None of these is exotic. All of them happen at real gigs.

**Readiness by use (pre-fix state):**

| Use | Verdict | Why |
|---|---|---|
| Single-interface TF/RTA work with an engineer watching the screen | Usable with care | DSP verified; reference loss and stale data are not flagged (AUD-03, AUD-04) |
| Cross-device TF (USB mic + other interface, or generator on another device) | Not usable above a few kHz | No drift compensation or warning (AUD-06) |
| SPL monitoring for a show | Usable with care | Frozen readings on device loss; peaks up to 3 dB low at HF (AUD-04, AUD-07) |
| SPL compliance logging | Not ready | Outages are concealed in the log (AUD-05) |
| Room acoustics (ISO 3382 parameters) | Usable for indications | Values accurate in simulation, but no ISO dynamic-range warnings (AUD-08) |
| Unattended or remote operation | Not ready | Generator auto-resume after reconnection (AUD-01) |

---

## Part B — Feature verification matrix

| Area | What was checked | Evidence | Result |
|---|---|---|---|
| Startup | Startup time, memory, restore of last workspace | [HW] process sampling; [CODE] `app_controller.cpp` | UI ready in ~1.1 s at 164 MB. No workspace restore (AUD-02) |
| Device enumeration | WASAPI endpoints, exclusive-mode format probing | [HW] (earlier session) | Pass |
| Capture | Shared-mode microphone capture | [HW] levels only, 0 glitches, clock +1.9 ppm | Pass |
| Render | Shared and exclusive (96 kHz, 24-bit, 480 frames) with silent output | [HW] 0 underruns, clock −8 ppm | Pass |
| Device loss and recovery | Unplug/replug of input and output | [SIM-E] S15, S16 | Streams recover automatically; generator resumes at full level (AUD-01); data not marked stale (AUD-04, AUD-05) |
| Hot-plug list refresh | Device list after add/remove events | [CODE] `DevicesPage.qml` | List refreshes only on button press (AUD-13) |
| ASIO, DirectSound streaming, exclusive capture, real hot-plug | — | [UNTESTED] | No hardware / not attempted |
| Calibration | Offset maths, verification, history | [UNIT] (existing tests) | Pass |
| Calibration persistence | Restart without opening a session | [CODE] | Calibration lost on restart (AUD-02); provenance not shown on meters (AUD-14) |
| Calibration with a real calibrator | — | [UNTESTED] | No calibrator |
| TF scenario 1: direct loopback | Engine, MTW, FIFO 8 | [SIM-E] S1 | 0.000 dB / 0.00° / coherence 1.0000: pass |
| TF scenario 2: known delays | 1, 5, 10, 20, 50, 300 ms with reflection and noise | [SIM-O] S2 | Exact: pass. 1200 ms (outside ±1 s search) reported "valid" at 0 % confidence (AUD-11) |
| TF scenario 3: known EQ | Peak +6 dB/1 kHz, LF shelf +4 dB, HF shelf −6 dB | [SIM-O] S3 | ≤ 0.026 dB / 0.13°: pass |
| TF scenario 4: low coherence | SNR 30, 10, 0, −10 dB | [SIM-O] S4 | Coherence matches theory plus expected estimator bias: pass |
| TF scenario 5: long FFT vs MTW | +10 dB Q8 resonance at 40 Hz | [SIM-O] S5 | 64K exact (−0.04 dB). MTW −1.0 dB and 16K −1.7 dB (resolution limit, not a bug) |
| TF scenario 6: reference interruption | Reference cut while the system plays | [SIM-E] S6 | Frozen, plausible trace, no flag (AUD-03) |
| Subwoofer delay | LR4 90 Hz + 20 ms | [SIM-O] S7 | Finds the IR peak (≈25 ms incl. LR4 group delay), as expected |
| Cross-device clocks | Measurement device +20 ppm | [SIM-E] S19, [SIM-O] S8, [CODE] | HF error grows over time (AUD-06) |
| PA alignment tests A–E | — | [UNTESTED] | No PA, microphone or interface |
| RTA | Band flatness; tone level (scalloping) | [SIM-O] S12 | 1/3 octave within 0.31 dB. Hann −1.42 dB half-bin scalloping (window property; flat-top −0.01 dB) |
| Spectrograph | Rendering and data path | [SIM-E] existing integration tests, [UI] screenshots | Pass; not field-tested |
| IR / room acoustics | T20/T30 against INR | [SIM-O] S10 | Values accurate; ISO 3382 dynamic-range rule not enforced or flagged (AUD-08) |
| SPL meters | Peak accuracy | [SIM-O] S9 | Sample peak up to −3.0 dB at 12 kHz (AUD-07) |
| SPL meters | Behaviour on input loss | [SIM-E] S16 | Last values keep being published as live (AUD-04) |
| SPL logging | Outage handling | [SIM-E] S16, [CODE] | Gap concealed (AUD-05) |
| SPL on a calibrated microphone | — | [UNTESTED] | No microphone or calibrator |
| Generator | Starts disabled, safety limit, large-step confirmation, emergency stop | [UNIT], [SIM-E] existing tests, [CODE] | Pass |
| Generator | Behaviour after output reconnection | [SIM-E] S15 | Resumes at full level (AUD-01) |
| Generator into a real PA | — | [UNTESTED] (deliberately: no sound played) | — |
| Live usability | Shortcuts, stale indication, readability | [CODE], [UI] screenshots | Two shortcuts only (AUD-10); no stale indication (AUD-04) |
| Stress | Engine load, 10-minute soak, device loss | [SIM-E] S14, S17, S18, S15, S16 | Stable, no dropouts; live IR is wasteful (AUD-09) |
| Long soak (hours) | — | [UNTESTED] | Only 10 minutes run |
| Smaart comparison | — | [UNTESTED] | No Smaart on this machine; DSP compared against analytic truth instead |
| Remote viewer / REST from a second device | — | [UNTESTED] | No second device |
| MSVC build | — | [UNTESTED] | No MSVC on this machine |

---

## Part C — Confirmed defects

Severity scale: CRITICAL (wrong measurement presented as right with no way to notice, crash, data corruption,
unsafe output); HIGH (wrong or lost data, or a safety gap, in a common field situation); MEDIUM (inaccuracy or
workflow fault with a workaround); LOW (cosmetic or minor); ENHANCEMENT. None of the confirmed defects is rated
CRITICAL: in each case a careful engineer has some visible clue (the coherence trace, the device page, a level
readout), but at a gig that clue is easy to miss.

### AUD-01 — Generator resumes at full level when its output device reconnects
- **Severity:** HIGH (safety). **Module:** engine / generator.
- **Environment:** [SIM-E] virtual cable, 48 kHz, 256-frame buffers; scenario S15.
- **Preconditions:** generator enabled on an output device, pink noise at −20 dBFS.
- **Steps:**
  1. Unplug the output device for 3 s.
  2. Plug it back in.
- **Expected:** the generator is muted when its device disappears. When the device comes back it stays muted until
  the operator re-enables it, then fades in.
- **Actual:**
  - The engine reconnects the stream within 2 s, and the generator is still enabled.
  - The first 5.3 ms block after reconnection already peaks at −15.1 dBFS (steady state −11.7 dBFS).
  - There is no fade-in and no operator action.
- **Evidence:** S15 output; `AudioEngine::Impl::checkSessions` recreates the output stream on the same mixer, so
  the voices keep their gains.
- **Impact:** a USB interface that drops out and comes back (cable knock, power glitch, driver reset) puts full-level
  test noise back into a PA. The engineer may have walked away or turned the amplifiers up in the meantime.
- **Resolution:** mute (disable) every generator routed to a device the moment the device is lost, and log why. On
  recovery, require explicit re-enable (with the normal fade-in).

### AUD-02 — Closing AETHER discards the workspace; nothing is restored on the next start
- **Severity:** HIGH (data loss). **Module:** app / session management.
- **Environment:** [CODE] `src/app/app_controller.cpp`, `src/data/src/model.cpp`, `Main.qml`; file-system check of
  `%LOCALAPPDATA%\AETHER\recovery`.
- **Preconditions:** devices opened, engines set up, traces captured, inputs calibrated, session not saved by hand.
- **Steps:**
  1. Close the main window.
  2. Start AETHER again.
- **Expected:** either a save prompt on close, or (better, as in Smaart) the last workspace comes back on the next
  start: devices, engines, captures, calibration, with generators off.
- **Actual:**
  - There is no prompt. The destructor writes the workspace to `recovery/session.json` and marks a clean shutdown.
  - Because the shutdown was clean, the next start does not offer the copy, and the start-up state is empty. No
    devices are open and no calibration is applied.
  - The first autosave, one minute into the new run, overwrites the copy.
  - Verified: the recovery copy from the audit's own app run (RTA, TF and SPL engines) was present with no
    `running.lock`, so it would not be offered.
- **Impact:** after a reboot or a closed laptop lid mid-show, the engineer rebuilds the setup from memory. That
  includes recalibrating the SPL microphone, and any unsaved captured traces are lost.
- **Resolution:** restore the last workspace on start: reopen devices, apply calibrations, restore traces, leave
  generators disabled. Keep the previous copy instead of overwriting it.

### AUD-03 — Transfer function shows a frozen, plausible trace after the reference is lost
- **Severity:** HIGH. **Module:** engine / transfer function; app TF page.
- **Environment:** [SIM-E] virtual cable, S6. FFT 16K, three averaging modes.
- **Preconditions:** TF running on a system with gain −6.02 dB.
- **Steps:**
  1. Cut the reference input while the system keeps playing.
  2. Wait 5 s.
- **Expected:** the trace is marked "reference lost" and the averages are not corrupted by silent reference frames.
- **Actual:**
  - In every mode the engine keeps publishing results and nothing in the result marks them as unreliable.
  - **Infinite:** magnitude unchanged at −6.02 dB, coherence falls to 0.37.
  - **Exponential:** magnitude −6.01 dB, coherence 0.008.
  - **FIFO:** magnitude drops to −300 dB (visible).
  - Coherence blanking is off by default, so with Infinite and Exponential the magnitude trace looks perfect.
  - The only clue is the reference level in a 10-pixel status line, which decays slowly (−64 dBFS after 5 s).
- **Impact:** an engineer EQs against a trace that stopped measuring anything.
- **Resolution:**
  - Gate frames whose reference (or measurement) level is at the noise floor, so they are not averaged.
  - Flag the result as *reference lost* or *measurement lost*, with the age of the last valid frame.
  - Show a banner on the TF page and dim the trace.

### AUD-04 — Measurements are not marked stale when an input device is lost
- **Severity:** HIGH. **Module:** engine (SPL engine), app (RTA/TF/SPL pages).
- **Environment:** [SIM-E] S16; [CODE] `spl_engine.cpp`, `measure_controllers.cpp`.
- **Preconditions:** SPL meter, TF and RTA running on one input device.
- **Steps:**
  1. Unplug the input device for 3 s.
- **Expected:** the meters show "no input" and traces show "stale".
- **Actual:**
  - TF/RTA engines stop publishing, and the pages keep drawing the last trace with no indication.
  - The SPL engine keeps publishing its last levels every 50 ms (34 readings in 2 s, LAF frozen at −30.4).
  - The SPL tiles look live. Device loss is only visible on the Devices page and as a transient notification.
- **Impact:** a frozen SPL number in a show where the limit is enforced; a frozen RTA during system tuning.
- **Resolution:**
  - Readings and results carry the time of their newest audio sample and the input connection state.
  - Pages show *NO INPUT* / *STALE* banners and grey out stale traces and meters.

### AUD-05 — SPL log conceals device outages
- **Severity:** HIGH (compliance data integrity). **Module:** engine (SPL engine), app (SPL logging).
- **Environment:** [SIM-E] S16; [CODE] `SplController`.
- **Preconditions:** SPL logging at 1 s intervals.
- **Steps:**
  1. Unplug the input device for 3 s.
  2. Plug it back in.
- **Expected:** the interval in progress is closed as partial, the log records "input lost" and "input restored"
  with the gap length, and coverage is visible in the report.
- **Actual:**
  - The interval that spans the outage is completed with post-outage audio. It ends 4.02 s after the previous record
    but claims 1.00 s.
  - No event is written to the hash-chained log. LAeq totals are computed only over the audio that arrived, with no
    statement that 3 s are missing.
- **Impact:** a noise-compliance log that looks complete but is not. The hash chain then certifies an incomplete
  record.
- **Resolution:**
  - The SPL engine detects gaps (no samples for > 1 s, or channel disconnected), closes the running interval as
    partial and emits gap start/end records.
  - The app writes *input lost* / *input restored* events into the log, and reports show coverage.

### AUD-06 — Cross-device transfer functions drift with no compensation or warning
- **Severity:** HIGH (accuracy). **Module:** engine (channel time mapping), transfer function.
- **Environment:** [SIM-E] S19: two virtual devices, measurement device clock +20 ppm, signal resampled by a 64-tap
  sinc interpolator as a real second clock would see it. [SIM-O] S8. [CODE] `mapIndex` in `audio_engine.cpp`.
- **Preconditions:** reference and measurement channels on different devices (USB measurement mic plus a separate
  interface, or the generator's internal reference on a different device from the measurement input).
- **Steps:**
  1. Run a TF.
  2. Find the delay.
  3. Keep measuring for a minute.
- **Expected:** drift is compensated, or at least the user is told the result is unreliable at HF.
- **Actual:**
  - Channels are mapped across devices with the nominal sample rate and one start-time anchor.
  - With +20 ppm, mean coherence at 5–10 kHz is 0.57 after 3 s and 0.33 after 63 s.
  - The 5–10 kHz magnitude reads −8.4 dB, then −11.5 dB, against a true −6.02 dB.
  - Delay tracking on (default "stop when stable") gives the same result. The 0 ppm control run is perfect (1.000,
    −6.02 dB).
- **Impact:** high-frequency response and phase are wrong by several dB on common two-device setups, with no
  warning.
- **Resolution:**
  - Detect reference and measurement channels on different clocks, and show it.
  - Estimate drift from the measured delay over time.
  - Compensate it frame by frame (integer plus fractional delay per frame), so averaging no longer smears.

### AUD-07 — Peak levels (LZpk/LCpk/LApk) are sample peaks and read low at high frequencies
- **Severity:** MEDIUM. **Module:** DSP / SPL meter.
- **Environment:** [SIM-O] S9, full-scale tones placed so the true peak falls between samples.
- **Expected:** +3.01 dB (AES17 peak of a full-scale sine).
- **Actual:**
  | Tone | Error |
  |---|---|
  | 1 kHz | −0.02 dB |
  | 4 kHz | −0.30 dB |
  | 8 kHz | −1.25 dB |
  | 12 kHz | −3.01 dB |
- **Impact:** peak limits (for example LCpeak 135/140 dB) can be under-read for HF-rich impulsive content. C
  weighting reduces the effect for real programme material.
- **Resolution:** 4× oversampled (true-peak) detection.

### AUD-08 — T20/T30 reported without warning when the dynamic range is below the ISO 3382 requirement
- **Severity:** MEDIUM. **Module:** DSP / IR analysis; IR page.
- **Environment:** [SIM-O] S10, exponential decay with RT 1.0 s and controlled noise floor.
- **Expected:** ISO 3382 requires the bottom of the evaluation range to be at least 10 dB above the noise, which
  means INR ≥ 35 dB for T20 and ≥ 45 dB for T30. Below that, the value should be flagged.
- **Actual:**
  - At INR 33.7 dB, T20 is reported as valid with no flag.
  - At INR 43.8 dB, T30 is reported as valid with no flag.
  - The values happen to be accurate here (1.04 s and 1.02 s) because the decay is ideal, but nothing tells the user
    the measurement does not meet the method's requirement.
- **Resolution:** flag each decay parameter against its INR requirement, prefer a compliant RT, and show and export
  the flag.

### AUD-09 — Live impulse response computed at the full 25 Hz publish rate
- **Severity:** MEDIUM (performance). **Module:** engine / transfer function.
- **Environment:** [SIM-O] S17 (offline replica of the engine), [SIM-E] S14.
- **Actual:**
  - Each publish runs a 32K inverse FFT plus about 100k vector appends without reserve. That is 53 of 65 ms of CPU per
    second of audio, 82 % of a TF engine's cost.
  - In the engine, one MTW TF takes 17.7 % of the analysis thread, and 16 TF engines take 75.9 %.
- **Impact:** limits the number of simultaneous TFs on slower field laptops.
- **Resolution:** compute the live IR at ≤ 5 Hz and reuse it in between; reserve the spectra vectors.

### AUD-10 — Almost no keyboard shortcuts
- **Severity:** MEDIUM (workflow). **Module:** app.
- **Environment:** [CODE] `Main.qml`.
- **Actual:** only emergency stop (Ctrl+Shift+M / Pause / F12) and Save exist. Capture, find delay, track, reset
  average and page switching all need the mouse.
- **Impact:** slow and error-prone during a soundcheck, often with one hand on a fader.
- **Resolution:** add Space capture, Shift+Space capture all, F find delay, T track, R reset averages, Alt+1…9
  pages, and an on-screen list (F1).

### AUD-11 — Delay finder band and search range not adjustable; out-of-range results reported as "valid"
- **Severity:** LOW. **Module:** DSP delay finder; TF page.
- **Environment:** [SIM-O] S2; [CODE] `TransferPage.qml`, `delay.cpp`.
- **Actual:**
  - Band (100 Hz–10 kHz) and search range (±1 s) exist in the engine and in sessions, but the UI has no control for
    them.
  - A 1200 ms delay is reported as −319 ms with confidence 0.00 but `valid = true`. The engine does not apply it
    (threshold 0.5), and the UI shows it in warning colour.
- **Resolution:** add band and range controls with presets (full range, subwoofer, long throw). Mark estimates
  invalid below the confidence threshold or at the search boundary.

### AUD-12 — Capture names use UTC time while the UI shows local time
- **Severity:** LOW. **Module:** app. **Environment:** [CODE] `measure_controllers.cpp` (`nowUtc().substr(11, 8)`);
  observed in earlier screenshots ("IR 07:33:55" at 14:33 local).
- **Resolution:** local time in trace names. Stored timestamps stay UTC.

### AUD-13 — Device list does not refresh on hot-plug
- **Severity:** LOW. **Module:** app / Devices page. **Environment:** [CODE] `DevicesPage.qml` refreshes only on its
  button.
- **Resolution:** refresh on device added, removed, lost and recovered events.

### AUD-14 — Calibration provenance not visible where levels are read
- **Severity:** LOW. **Module:** app / SPL page.
- **Environment:** [CODE] `SplPage.qml`.
- **Actual:** a calibrated meter shows dB SPL, but not how or when it was calibrated (calibrator, sensitivity or
  manual offset; date).
- **Resolution:** show method and local date/time on each SPL tile.

### Found while fixing (after the initial audit run)

These two were found by reading the settings code while wiring the new delay-finder controls. They are confirmed by
the code alone (deterministic, no environment dependence) and covered by a regression test. They were not observed
in the running application before the fix.

### AUD-15 — Changing any transfer-function setting resets "Avg type" from Polar to Complex
- **Severity:** MEDIUM. **Module:** data (settings loader); TF page.
- **Environment:** [CODE] `json_io.cpp`, `fromJson(TransferConfig)`. An absent `averagingType` key was read as an
  empty string, which means Complex. The TF page sends one key per change.
- **Preconditions:** Avg type set to Polar.
- **Steps:**
  1. Change any other TF setting, for example smoothing.
- **Expected:** Polar is kept.
- **Actual:** the engine silently switches to Complex (vector) averaging. The combo box shows Complex after the next
  refresh.
- **Impact:** results change where the phase varies between frames (wind, moving air, long throws), without the
  engineer having chosen it.
- **Resolution:** keys absent from a partial update keep their value. Regression test: *AUD-15/16 partial settings
  updates keep the other settings*.

### AUD-16 — Changing a generator setting removes all output routes and resets the mode
- **Severity:** MEDIUM. The fault fails safe (silence). **Module:** data (settings loader); Generator page.
- **Environment:** [CODE] `fromJson(GeneratorSettings)` cleared `routes` unconditionally and defaulted `mode` to
  Mono. The Generator page sends partial updates (`{signal: …}`, `{fadeInMs}`, `{mode}`, `{files}`).
- **Preconditions:** outputs 1 and 2 routed, MultiMono mode.
- **Steps:**
  1. Change the signal type, the fade time or the files.
- **Expected:** routing and mode are kept.
- **Actual:**
  - Routing is removed, so there is no output and *Enable output* is greyed.
  - MultiMono reverts to Mono.
  - The device-configuration loader had the same pattern (share mode and sample format fell back to Shared/Float32)
    but is only fed complete documents today.
- **Resolution:** as AUD-15, in all three loaders. Same regression test.

### Investigated, not defects
- **Group delay without delay compensation (S11):** 1.0 ms standard deviation at 20 dB SNR.
  - An analytic check shows the estimator and smoother are exact (0.000 ms unsmoothed, 0.003 ms smoothed).
  - The noise is the normal estimation noise of a phase derivative over 5.9 Hz with an uncompensated 2 ms delay.
  - Workflow note: compensate the delay before reading group delay.
- **Coherence floor at low SNR (S4):** 0.196 measured where theory gives 0.091 at −10 dB SNR. This is the known
  positive bias of the coherence estimator with eight averages.
- **Subwoofer delay reads 25 ms for a 20 ms path (S7):** the finder reports the impulse-response peak, which includes
  the ≈5 ms group delay of the LR4 low-pass. That is correct behaviour; crossover alignment is a phase task (see D-1).
- **MTW reads a Q8 40 Hz resonance 1.0 dB low (S5):** the longest MTW window (32K at 48 kHz) has ~1.5 Hz bins. Use a
  64K–128K fixed FFT for room modes.
- **Hann scalloping on tones (S12):** −1.42 dB at half-bin offset. This is the window's property; Flat Top reads
  −0.01 dB.

---

## Part D — Missing features (field perspective)

| ID | Missing | Why it matters | Priority |
|---|---|---|---|
| D-1 | Trace offset tools: delay, gain and polarity offsets on captured traces; predicted complex sum of two traces; phase-difference view | Main/sub and main/fill alignment is done by overlaying phase and predicting the sum. Today the user must re-measure for every trial delay. | High |
| D-2 | Stale/age indication in the remote viewer and REST data | The web viewer shows the last value even when the engine is not measuring | Medium. Implemented with the fixes (NO DATA/NO INPUT on the card; REST and WebSocket carry `stale`, `inputConnected`, `dataAge`); not tested from a second device |
| D-3 | Unwrapped phase view | Easier reading of LF phase and of crossover slopes | Medium |
| D-4 | Global (not per-session) generator presets and named measurement configurations | Reusing a rig setup across shows | Medium |
| D-5 | Spectrograph history scroll-back; RTA second (delta) cursor; plot image export | Analysis and reporting | Low |
| D-6 | Tone-level readout independent of window scalloping (power sum of the main lobe) | Reading calibrator and test tones with Hann | Low |
| D-7 | AES75 / M-noise workflow; normative ST 2095-1 pink noise | Standards-based loudspeaker testing | Low |
| D-8 | Drift compensation for single-channel IR measurements across devices | Sweep IRs on two devices smear at HF | Low |

---

## Part E — DSP accuracy (simulated)

All values are [SIM-O] unless marked [SIM-E]. "True" is the exact analytic answer.

| Test | Condition | Measured | True | Error |
|---|---|---|---|---|
| TF loopback [SIM-E] | MTW, FIFO 8, 30 Hz–16 kHz | 0 dB, 0°, coherence 1.0000 | 0 dB, 0°, 1 | 0.000 dB / 0.00° |
| TF known EQ | FFT 16K, Infinite | — | analytic biquads | max 0.014 dB / 0.07° |
| TF known EQ | MTW | — | analytic biquads | max 0.026 dB / 0.13° |
| Delay finder | 1, 5, 10, 20, 50, 300 ms, −6 dB reflection, −30 dB noise | exact to 0.001 ms, confidence 1.00 | — | 0 |
| Delay finder | 1200 ms (outside ±1 s) | −319 ms, confidence 0.00, "valid" | not found | AUD-11 |
| Coherence vs SNR | 30 / 10 / 0 / −10 dB, FIFO 8 | 0.999 / 0.909 / 0.531 / 0.196 | 0.999 / 0.909 / 0.500 / 0.091 | estimator bias at low SNR (expected) |
| LF resonance | +10 dB Q8 at 40 Hz | 4K: unresolved; 16K +6.73; 64K +9.80; MTW +8.61 | +10.00 | bias at the read bin −1.70 / −0.04 / −1.01 dB |
| Clock drift (offline) | 20 ppm, FFT 16K FIFO 8 | coherence 0.667 and −1.60 dB at 10 kHz | 1.0, 0 dB | AUD-06 |
| Clock drift [SIM-E] | +20 ppm, MTW, 63 s | 5–10 kHz coherence 0.33, −11.5 dB | 1.0, −6.02 dB | AUD-06 |
| Peak level | full-scale tone, worst phase, 1/4/8/12 kHz | +2.99 / +2.71 / +1.76 / +0.00 dB | +3.01 dB | up to −3.01 dB (AUD-07) |
| RT (ISO 3382) | RT 1.0 s, INR 60 / 45 / 35 / 25 dB | T30 0.99 / 1.02 / invalid / invalid; T20 0.99 / 1.00 / 1.04 / invalid | 1.00 s | values accurate; compliance not flagged (AUD-08) |
| RTA pink flatness | 30 s, 1/3 octave, 50 Hz–16 kHz | 0.31 dB spread | 0 | pass |
| RTA pink flatness | 1/12 octave | 0.92 dB spread (12 bands under-resolved at 16K, flagged) | 0 | pass |
| Tone level, half bin off | Hann / Flat Top | −1.42 / −0.01 dBFS | 0 dBFS | window property |

---

## Part F — Workflow improvements (live-sound perspective)

1. **Trust indicators everywhere.** Every live view should say whether it is live, stale, gated or missing its
   reference, in large type and colour. The engineer must never have to infer this from a coherence trace.
2. **One-key actions.** Capture, find delay, track, reset and page switching from the keyboard, plus a visible key
   list.
3. **Alignment toolkit (D-1).**
   - Delay finder presets per job (subwoofer 20–150 Hz, long throw 500 Hz–4 kHz, full range).
   - Trace offsets and a predicted sum, so a sub/main delay can be dialled in once from two captures.
4. **Restore the workspace on start.**
   - Reopen devices, re-apply calibrations (showing when they were made), restore captures.
   - Keep generators off.
5. **Readable at a distance.** The SPL main number is already 52 px. The secondary values (14 px) and labels (9 px)
   are too small to read from a meter away; a "large type" option would help.
6. **Know the clock domains.** Show on the TF page when reference and measurement come from different devices, and
   whether drift is being compensated.

---

## Part G — Performance (measured)

All load figures are the analysis thread's busy fraction of wall time (one thread). 16 logical processors were
available, so 100 % of one thread is about 6 % of the machine.

**Engine load by configuration [SIM-E] (S14, 48 kHz, 256-frame buffers):** Real-time figures vary by a few
percent between runs; these are from the recorded run.

| RTA (32K, 75 %) | TF (MTW) | SPL | Analysis load | Input overflows |
|---|---|---|---|---|
| 0 | 0 | 0 | 0.3 % | 0 |
| 1 | 0 | 0 | 5.6 % | 0 |
| 0 | 1 | 0 | 17.7 % | 0 |
| 0 | 0 | 1 | 1.5 % | 0 |
| 1 | 1 | 1 | 21.7 % | 0 |
| 4 | 4 | 2 | 39.1 % | 0 |
| 8 | 8 | 4 | 57.5 % | 0 |
| 0 | 16 | 0 | 75.9 % | 0 |

**TF cost breakdown [SIM-O] (S17), per second of audio:**

| Part | Cost |
|---|---|
| Frames (FFT and accumulation) | 9.7 ms |
| Spectra assembly | 1.6 ms |
| Derivation | 0.7 ms |
| Live IR | 53.3 ms (AUD-09) |
| **Total** | 65.4 ms (6.5 % of one core) |

**10-minute soak [SIM-E] (S18):** 4 RTA + 4 TF (tracking on) + 2 SPL with 1 s logging.
- 0 input overflows and 0 output xruns.
- TF result stable at −6.019 to −6.023 dB; delay locked at 1.000 ms.
- 1200 of 1200 log records written.
- Working set 183 → 214 MB, flat after about 6 minutes. This is consistent with the fixed-size averaging buffers
  (about 21 MB per MTW TF engine) filling up, not a leak.
- Mean load 43 %. The 87 % maximum coincided with other audit runs on the same machine, so it is not a clean figure.

**Application [HW, hidden render mode]** (`Aether.exe --test-cable --demo-script --shot …`):
- UI up and engines running about 1.1 s after launch, at a 164 MB working set.
- About 18 % of one core with the demo engines running.
- Peak 274 MB while grabbing screenshots.
- On-screen GPU rendering cost at 60 fps was not measured.

---

## Part H — Prioritized backlog

| # | Pri | Problem | Solution | Module | Complexity | Benefit | Acceptance criteria | Depends on |
|---|---|---|---|---|---|---|---|---|
| 1 | P1 | AUD-01 generator auto-resume | Mute generators of a lost device; re-enable manually | engine | S | Safety | S15: generator disabled after loss, output silent after replug until re-enabled | — |
| 2 | P1 | AUD-03 reference loss | Reference/measurement level gate, result flags and age, TF banner | engine, app | M | Trust | S6: frames gated, result flagged within 1 s, magnitude not corrupted in any averaging mode | — |
| 3 | P1 | AUD-04 stale data | Data time and connection state in results and readings; banners; greyed traces | engine, app | M | Trust | S16: SPL readings flagged stale within 1 s of loss; TF/RTA pages show stale | 2 |
| 4 | P1 | AUD-05 log gaps | Gap detection in the SPL engine, partial intervals, lost/restored log events | engine, app, data | M | Compliance | S16: partial record closed at loss, gap events with duration, hash chain verifies | 3 |
| 5 | P1 | AUD-02 workspace loss | Restore the last workspace on start (generators off); keep previous copy | app, data | M | Reliability | Restart restores devices, engines, traces, calibrations; generators disabled | — |
| 6 | P1 | AUD-06 cross-device drift | Clock-domain detection, drift estimate from delay history, per-frame integer and fractional alignment | engine, DSP | L | Accuracy | S19 at +20 ppm: 5–10 kHz within 0.5 dB and coherence > 0.95 after 60 s | — |
| 7 | P2 | AUD-07 sample peak | 4× oversampled true-peak detection | DSP | S | Accuracy | S9: error ≤ 0.5 dB to 12 kHz | — |
| 8 | P2 | AUD-08 ISO dynamic range | Per-parameter INR flags; compliant RT preferred; shown and exported | DSP, app | S | Correct reporting | S10: T20 flagged at INR < 35 dB, T30 at < 45 dB | — |
| 9 | P2 | AUD-09 live IR cost | Live IR at ≤ 5 Hz; reserve vectors | engine | S | Capacity | S14: one MTW TF ≤ 50 % of the previous load | — |
| 10 | P2 | AUD-10 shortcuts | Keyboard actions and help overlay | app | S | Speed | Keys work on RTA/TF pages; not triggered while typing in fields | — |
| 11 | P3 | AUD-11 delay finder UI | Band/range fields and presets; validity rule | DSP, app | S | Alignment | S2: 1200 ms with ±1 s range reported invalid; S7 preset available | — |
| 12 | P3 | AUD-12 UTC names | Local time in names | app | XS | Clarity | Names match the clock | — |
| 13 | P3 | AUD-13 hot-plug list | Refresh on device events | app | XS | Convenience | List updates without the button | — |
| 14 | P3 | AUD-14 calibration provenance | Method and date on SPL tiles | app | XS | Trust | Tile shows method and local date | 5 |
| 14a | P2 | AUD-15/16 partial settings updates | Absent keys keep their value in all settings loaders | data | XS | Correct settings | Regression test passes; routes, mode and averaging type survive single-key updates | — |
| 15 | P2 | D-1 alignment toolkit | Trace offsets, predicted sum, phase difference | app, DSP | L | Alignment speed | Sub/main delay chosen from two captures | 11 |
| 16 | P3 | D-2 remote staleness | Age/flags in REST and WebSocket data | app | S | Remote trust | Viewer shows STALE | 3 |
| 17 | P3 | Cost of continuous delay tracking (found in the post-fix soak): 2^19-point search per engine per second | Shorter search blocks (2^16–2^17) while tracking a known delay | engine | S | Capacity on slow laptops | Four tracking engines below 0.1 cores of worker CPU; same tracking accuracy (S19, engine tests) | — |

---

## Top 5 improvements

1. **Never show stale or reference-less data as live** (AUD-03, AUD-04). This is the single biggest risk to a
   correct tuning decision.
2. **Make SPL logs honest about outages** (AUD-05). A compliance log that hides gaps is worse than no log.
3. **Generator safety on reconnection** (AUD-01). Full-level noise must never come back on its own.
4. **Keep the workspace across restarts** (AUD-02). A field tool has to survive a reboot mid-show without losing
   calibration or captures.
5. **Handle two-device clocks** (AUD-06). Detect, warn and compensate, so USB-mic-plus-interface rigs measure HF
   correctly.

---

## Fix verification

Retested on 2 December 2026, after the fixes, with the same harness scenarios. The raw output is in
[field_audit/after_fixes.txt](field_audit/after_fixes.txt) and
[field_audit/soak_after_fixes.txt](field_audit/soak_after_fixes.txt).
- **Regression tests:** each defect has one in `tests/test_field_audit.cpp`. The full suite is 61 test cases with
  18,016 assertions, all passing.
- **UI checks:** UI changes were checked in hidden-render screenshots, with faults injected through the virtual test
  cable (`--demo-fault unplug@N|refcut@N`).
- **Not counted as fixed:** an item is "Fixed" only when it was retested; otherwise it says what was and was not
  exercised.

| ID | Change | Retest: before → after | Regression test | Status |
|---|---|---|---|---|
| AUD-01 | A lost output device mutes and disables its generators at once; they stay off after reconnection, and the Generator page says why | S15: after replug the first block was −15.1 dBFS with the generator still enabled → silence (−300 dBFS), generator disabled with "muted: its output device was lost" | AUD-01 | **Fixed** [SIM-E] |
| AUD-02 | The last workspace is restored on start (devices, engines, traces, calibrations; generators off), with a setting and `--no-restore`. Five previous copies are kept and test modes use their own copy. A restore no longer leaves the toolbar on "OUTPUTS MUTED" | End to end (test mode with `--restore`): virtual device reopened, 3 engines restored with their 1.516 ms delay, generator off, event log entry, normal toolbar (screenshots) | session round-trip test | **Fixed** [SIM-E, UI]. Not exercised with real devices |
| AUD-03 | Quarter-frame signal gate (−90 dBFS, adjustable); *reference lost*/*measurement lost* flags; red banner; faint dashed traces; amber "waiting for signal" before any valid frame | S6, 5 s after the cut. Infinite: −6.02 dB/coh 0.367 → −6.02 dB/coh 1.000, flagged. FIFO: −300 dB → −6.02 dB/1.000, flagged. Exponential: −6.01 dB/0.008 → −6.02 dB/1.000, flagged | AUD-03 (all three modes) | **Fixed** [SIM-E, UI] |
| AUD-04 | `stale`, `inputConnected` and data age in SPL readings and TF results; RTA staleness detected by the controller; *NO DATA*/*NO INPUT* banners; greyed SPL values; no alarm evaluation on frozen values; the same in the remote web viewer | S16: during the outage SPL readings are flagged stale (age 2.9 s, input disconnected) and TF results stale; both clear after replug (screenshots of TF, RTA, SPL) | AUD-04/05 | **Fixed** [SIM-E, UI]. Remote viewer not opened from a second device |
| AUD-05 | The running interval is closed as *partial* at the loss; gap start/end records; *input-lost*/*input-restored* events in the hash-chained log; coverage line in the PDF report | S16: one record silently spanned 4.02 s → sequence `1.00 1.00 1.00 1.00 0.02p [gap 3.04 s] 1.00 1.00 1.00 1.00`; largest spacing outside declared gaps 1.02 s | AUD-04/05 | **Fixed** [SIM-E]. The PDF coverage line was not rendered in a test run |
| AUD-06 | Cross-clock detection; drift estimated from delay probes every 2 s; per-frame integer and fractional reference alignment; TF page shows the drift and whether it is compensated | S19 at +20 ppm, t = 65 s: 5–10 kHz coherence 0.330 → 1.000, \|H\| −11.52 → −6.02 dB (true −6.02); estimate +19.99 ppm. Also verified at 0 ppm (−0.00) and −50 ppm (−49.98) | AUD-06 (+50 ppm through the engine), AUD-06 fractional alignment | **Fixed** [SIM-E]. Not exercised with two real interfaces |
| AUD-07 | 4× oversampled true-peak detection for LApk/LCpk/LZpk | S9, worst case over 64 sampling phases: 12 kHz −3.01 → −0.17 dB; 16 kHz −0.30 dB; never over-reads | AUD-07 | **Fixed** [SIM-O] |
| AUD-08 | INR rule per decay parameter (20/35/45 dB); RT60 prefers a compliant fit; `*` in the table with a footnote, `!` in the CLI, `*_range_ok` columns in CSV | S10: INR 43.8 dB → T30 flagged, RT60 taken from T20 (compliant); INR 33.7 dB → T20 flagged, RT60 flagged | AUD-08 | **Fixed** [SIM-O]. The table footnote was not rendered in a screenshot (needs the *All bands* tab) |
| AUD-09 | Live IR refreshed at most 5 times a second; spectra vectors reserved | S14: one MTW TF 17.7 % → 7.7 % of the analysis thread; 16 TF 75.9 % → 44.5 %; 8 RTA + 8 TF + 4 SPL 57.5 % → 43.0 %. S17 replica: 65.4 → 26.8 ms of CPU per second of audio | existing live-IR test | **Fixed** [SIM-E] |
| AUD-10 | Space, Shift+Space, R, F, T, Alt+1…0, F1 key list | Built; footer hint visible in screenshots | — | **Implemented, not retested.** No keyboard injection on this machine; needs a hands-on check |
| AUD-11 | An estimate is valid only with confidence ≥ 0.25 and a peak inside the range; band/range fields and presets; explanatory "not found" text | S2: 1200 ms with a ±1 s range: `valid true` → `valid false`; all in-range delays unchanged | AUD-11 | **Fixed** [SIM-O]. Preset combo box rendered (screenshot) |
| AUD-12 | Local time in TF/RTA capture names and IR result names | IR result named "IR 19:30:15" at 19:30 local (was "IR 12:28:14") | — | **Fixed** for IR (screenshot). TF/RTA names use the same local-time helper but no capture was taken |
| AUD-13 | Device list refreshes on device added/removed/lost/recovered events | — | — | **Implemented, not retested.** Needs a real hot-plug |
| AUD-14 | Calibration method and local date on SPL tiles | Tile layout checked (uncalibrated case) | — | **Implemented, not retested** with a calibrated input (no calibrator) |
| AUD-15/16 | Absent keys keep their values in the TF, generator and device-config loaders | Polar, routes, MultiMono, share mode and format survive single-key updates | AUD-15/16 | **Fixed** [UNIT] |

**Performance after the fixes [SIM-E]:** analysis-thread load in Part G's configurations is now 0.2 / 4.0 / 7.7 / 1.7
/ 14.9 / 29.3 / 43.0 / 44.5 %, with no overflows.

10-minute soaks after the fixes, same configuration as before:
- **Stability (both runs):** 0 input overflows and 0 output xruns; TF result −6.019 to −6.022 dB; delay locked at
  1.000 ms; 1200 of 1200 log records.
- **First run** ([soak_after_fixes.txt](field_audit/soak_after_fixes.txt)): the load was 21–29 % for four minutes,
  then rose to 70–75 % from about 19:42 to the end.
  - **Timing:** the rise started a minute after a git commit was made on the same machine (19:41) and lasted to the
    end, with memory swinging between 210 and 260 MB.
- **Repeat** ([soak_after_fixes_repeat.txt](field_audit/soak_after_fixes_repeat.txt)), run with CPU logging:
  - **Load:** steady at 26–35 % (mean 28.2 %), against 43 % before the fixes.
  - **Process CPU:** constant at 0.54–0.64 cores for all threads.
  - **Memory:** 184 → 205 MB, with one transient sample of 286 MB.
  - **Machine:** other activity put system-wide CPU between 2 and 54 % during the run.
- **Conclusion:** the rise in the first run is attributed to outside load on the machine, not to AETHER. This is not
  proven, because that run had no CPU logging.
- **Observation (not a defect):** continuous delay tracking runs a 2^19-point delay search per engine per second.
  With four tracking engines that is roughly 0.3 cores of worker threads and transient memory of up to about 80 MB.
  A shorter search block for tracking would cut both.

**Readiness after the fixes:**

| Use | Before | After | What is still needed |
|---|---|---|---|
| Single-interface TF/RTA work | Usable with care | Ready for supervised field trials | Validation on real interfaces and loudspeakers; Smaart side-by-side |
| Cross-device TF | Not usable above a few kHz | Usable once the drift estimate is in (about 8 s of steady signal) | Trial with a USB measurement microphone plus a separate interface |
| SPL monitoring | Usable with care | Stale states visible; true peaks | Calibrated microphone and calibrator check |
| SPL compliance logging | Not ready | Outages recorded and reported | Multi-hour soak on real hardware; review of the report by a compliance user |
| Room acoustics | Indications | ISO 3382 dynamic range flagged | Measurements in real rooms |
| Unattended or remote operation | Not ready | Generator safe on reconnection; stale states shown remotely | Test from a second device; real USB unplug/replug |

**Still open:**
- **Alignment and data features:** D-1 (trace offsets and predicted sum for sub/main alignment), D-3 (unwrapped phase),
  D-4 (global generator presets and named configurations), D-5 to D-8. D-1, D-3 and D-4 were built and verified in
  [round 2](FIELD_AUDIT_ROUND2.md).
- **Toolchain:** the MSVC build.
- **Hardware:** everything in Part B marked [UNTESTED], above all real-hardware validation of all of the above.
