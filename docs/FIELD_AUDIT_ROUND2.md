# AETHER — field audit, round 2

Audit date: 3 December 2026. Same machine, toolchain and evidence rules as round 1 ([FIELD_AUDIT.md](FIELD_AUDIT.md)).

Round 1 found 16 defects and fixed them, mostly signal-integrity and safety problems. Round 2 audits the build
that came out of round 1. It adds new scenarios where round 1 did not reach: other sample rates, buffer sizes,
multichannel mapping, SPL linearity and timing, sub/main alignment, troubleshooting, large trace libraries and
reflections. It retests round-1 items left open, and it looks hard at the PA alignment workflow (tests B–D of the
brief).

**Evidence tags** are as in round 1:

| Tag | Meaning |
|---|---|
| **[HW]** | Real hardware |
| **[SIM-E]** | Simulated through the real engine in real time |
| **[SIM-O]** | Simulated offline with exactly known answers |
| **[CODE]** | Read in the source |
| **[UI]** | Hidden-render screenshot of the real application |
| **[UNTESTED]** | Not exercised |

**No physical acoustic measurement was made.** There is no measurement microphone, calibrator, PA, multichannel
interface or Smaart on this machine. The new scenarios are `aether-audit S20` to `S27`, plus the diagnostic `S20b`
(FIFO sweep). Their raw output is in [field_audit/round2_before.txt](field_audit/round2_before.txt).

Real-time load figures in that file are higher than in round 1 because a two-hour soak ran at the same time.

---

## Part A — Executive assessment (state after round 1, before round 2 fixes)

**Verdict: suitable for laboratory experimentation and basic system checks. Not yet suitable for professional
system alignment.**

Round 2 found a defect that round 1's scenarios could not reach, and it is the worst one so far. The transfer
function's FIFO averaging can average the cross-spectrum and the auto-spectra over **different sets of frames**:
- **When:** with long FFTs or long FIFOs.
- **What the engineer sees:** the magnitude is then wrong by up to 3.4 dB at 48 kHz (FFT 32K, FIFO 32; MTW with FIFO
  32 or more) and by up to 6.3 dB at 192 kHz with the *default* settings. Coherence still shows 1.000, so nothing on
  screen warns the engineer.
- **Why round 1 missed it:** every round-1 test used FIFO 8 or Infinite averaging, which happen to be consistent at
  48 kHz.

This is exactly the "beautiful graph, wrong answer" failure the brief warns about.

**What holds up [SIM-E/SIM-O]:**
- 44.1/48/96 kHz transfer functions are exact.
- Buffer sizes from 64 to 4096 frames run without a glitch, with correctly reported latency.
- All seven inputs of an 8-channel device map correctly.
- SPL linearity, Leq integration, L10/L50/L90 and the F/S decay rates are all within 0.05 dB.
- Polarity inversion is detected.
- The three real reflections of a test IR are found at the right times and levels.

**What a working system engineer still cannot do:**
- **Align subs to mains, or fills and delays to mains, with the tool's help.** AETHER shows two curves and nothing
  else: no trace offsets, no predicted sum, no phase difference, no alignment calculation (S24).
- **Get told when a measurement is bad.** Coherence 0.12 from an uncompensated delay produces no warning (S25).

| Use | Verdict now | Main blocker |
|---|---|---|
| Laboratory experimentation | Yes | — |
| Basic system checks (RTA, level, polarity, single TF at default settings, 44.1–96 kHz) | Yes, with care | AUD-17 for long FFT/FIFO |
| Small-event system alignment | Not reliably | AUD-17; no alignment tools (R2-D1); no quality warnings (AUD-20) |
| Professional live-sound work | No | As above, plus no in-page trace comparison (R2-D2) |
| Demanding system engineering | No | As above, plus everything untested on real hardware (Part B) |

---

## Part B — Feature verification matrix (current build, before round-2 fixes)

| Module / feature | Expected behaviour | Actual behaviour | Status | Severity |
|---|---|---|---|---|
| TF loopback 44.1/48/96 kHz | Exact | 0.000 dB / 0.00° / coherence 1.0000 [SIM-E S20] | Pass | — |
| TF at 192 kHz (default MTW, FIFO 8) | Exact | Up to 6.3 dB magnitude error at 50–300 Hz, coherence 1.000 [SIM-E S20/S20b] | **Fail** | CRITICAL (AUD-17) |
| TF with long FIFO / long FFT at 48 kHz | Exact | MTW FIFO 32: 0.88 dB; FFT 32K FIFO 32: 3.37 dB; FFT 64K FIFO 16: 4.66 dB in one run, 0.004 dB in another [SIM-E S20b] | **Fail** | CRITICAL (AUD-17) |
| TF known EQ, delays, reference loss, drift | As round 1 | Pass (round 1 retest) | Pass | — |
| Buffer sizes 64–4096 | No glitches, exact, latency reported | 0 xruns, 0.000 dB, latency 1.3–85.3 ms correct [SIM-E S21] | Pass | — |
| Multichannel mapping (8 ch) | Each input on the right channel | 7/7 delays and gains correct [SIM-E S22] | Pass | — |
| Sample-rate mismatch between devices | Refused clearly or converted | Refused with "device runs at X Hz but the session runs at Y Hz" [CODE] | Pass | — |
| Delay finder | Correct delay, polarity | Exact; inversion reported [SIM-O S2, S25] | Pass | — |
| Low-coherence handling | Coherence drops; engineer warned | Coherence correct (0.84/0.27/0.12 for 20/60/120 ms uncompensated); no warning, captures not checked [SIM-O S25, CODE] | **Fail** | MEDIUM (AUD-20) |
| Sub/main, fill, delay alignment | Tool shows interaction and helps choose delay/polarity | Overlay only; no offsets, sum, phase difference or calculation [SIM-O S24, CODE] | **Fail** | HIGH (R2-D1) |
| Trace comparison on the TF/RTA page | Toggle, offset, compare without leaving the page | Traces are only managed on the Data page [CODE] | **Fail** | HIGH (R2-D2) |
| Phase display | Wrapped and unwrapped | Wrapped only [CODE] | Partial | MEDIUM (R2-D3) |
| RTA flatness, banding, scalloping | As round 1 | Pass [SIM-O S12] | Pass | — |
| RTA peak hold, cursor, spectrograph | Usable at a gig | Implemented; no scroll-back of history, no delta cursor [CODE, UI] | Partial | LOW (R2-D7) |
| IR reflections | Real reflections listed | 3/3 real reflections exact, but 17 diffuse-tail peaks also listed (20 entries) [SIM-O S27] | **Fail** | MEDIUM (AUD-19) |
| IR decay parameters, ISO range | As round 1 | Pass | Pass | — |
| SPL linearity / Leq / Ln / F-S timing | Exact | Within 0.05 dB; 34.7 and 4.34 dB/s [SIM-O S23] | Pass | — |
| SPL calibrated display and provenance | dB SPL with method and date | "cal: manual · 03 Dec 2026 00:31", dB SPL [UI, `--demo-cal`] | Pass | — (AUD-14 retested) |
| SPL historical data | Review a stored log in the app | Stored logs can be verified and exported only; no in-app chart [CODE] | **Fail** | MEDIUM (R2-D5) |
| SPL outages, alarms, PDF | As round 1 | Pass (round 1) | Pass | — |
| Generator safety, routing | As round 1 | Pass | Pass | — |
| Generator presets | Available in every session | Stored per session only [CODE] | Partial | MEDIUM (R2-D4) |
| Measurement presets (main / sub / fill set-ups) | One-click switch | None [CODE] | **Fail** | MEDIUM (R2-D4) |
| Device hot-plug list refresh | List updates by itself | Signal wired; the screenshot cannot show the virtual device's entry (list is longer than the page) | Untested | (AUD-13) |
| Device page meters of a lost device | Clearly not live | Dimmed bar, but the last level stays as a number; generator tap keeps its last level [UI] | **Fail** | LOW (AUD-21) |
| Device page drift note | Current behaviour | Says drift is "followed by delay tracking"; it is now compensated [UI] | **Fail** | LOW (AUD-22) |
| Workspace autosave with a large library | No interruption | 500 traces: 107 MB written on the UI thread every minute, 0.6 s save → UI stalls [SIM-O S26, CODE] | **Fail** | MEDIUM (AUD-18) |
| Session load, 500 traces | Reasonable | 2.6–3.1 s [SIM-O S26] | Pass | — |
| Plot export for reports | PNG of a graph | Not available [CODE] | **Fail** | LOW (R2-D6) |
| Keyboard shortcuts | Work | Not exercised (no keyboard injection on this machine) | Untested | — |
| Remote viewer from a second device | Live and stale states | Not exercised | Untested | — |
| Two-hour monitoring soak | No leaks, no lost records | 120 min: 0 overflows, 0 xruns, no lost SPL record, no memory growth; an unexplained CPU step at 95 min (Part G) [SIM-E S18] | Pass | — |
| ASIO, DirectSound streaming, exclusive capture, real hot-plug, MSVC, Smaart A/B, real PA tests A–E | — | — | Untested | — |

---

## Part C — Confirmed bugs

### AUD-17 — FIFO averaging of cross- and auto-spectra can use different frames (wrong TF magnitude, perfect coherence)
1. **ID:** AUD-17. **Severity:** CRITICAL. **Module:** DSP (`SpectralAverager`, `TransferAccumulator`); affects
   TF engines and dual-channel IR measurements.
2. **Environment:** [SIM-E] virtual cable, 48 and 192 kHz, gain 0.5 + 1 ms, delay compensated.
3. **Preconditions:** FIFO averaging, plus either a long FFT/FIFO combination at 48 kHz or any MTW measurement at
   192 kHz.
4. **Steps:**
   1. Set FFT 32K and FIFO 32, or MTW with FIFO ≥ 32, or run at 192 kHz with the default MTW and FIFO 8.
   2. Measure a known linear system.
5. **Expected:** −6.02 dB everywhere, coherence 1.
6. **Actual:**
   - 3.37 dB error (FFT 32K / FIFO 32), 0.88 dB (MTW / FIFO 32), 0.41 dB (MTW / FIFO 64), up to 6.3 dB (192 kHz
     default).
   - Coherence reads 1.000 at the wrong points.
   - FFT 64K / FIFO 16 read 4.66 dB wrong in one run and 0.004 dB in another, so the error is also intermittent.
7. **Evidence:** S20, S20b. **Root cause [CODE]:** each averager sizes its FIFO from a memory budget divided by its
   element size. For large FFTs the complex cross-spectrum averager gets fewer slots than the real auto-spectrum
   averagers and starts grouping frames. `H = Gxy/Gxx` is then a ratio of averages over different frames.
8. **Impact:** a wrong frequency response at exactly the settings an engineer chooses for stable LF detail, with
   nothing on screen to show it. EQ decisions made from it are wrong.
9. **Resolution:** one FIFO layout for every averaged quantity of an accumulator, chosen from the largest element
   type. Regression test at 48 and 192 kHz.

### AUD-18 — Autosave writes the whole workspace on the UI thread
1. **Severity:** MEDIUM. **Module:** app / sessions.
2. **Environment:** [SIM-O] S26 timings; [CODE] `AppController::onTick` → `RecoveryManager::autosave`.
3. **Preconditions:** a large trace library.
4. **Steps:**
   1. Capture several hundred traces (S26: 500 × 2048 points).
   2. Keep working.
5. **Expected:** no interruptions.
6. **Actual:** every minute the UI thread serialises the workspace: 107 MB of JSON, 0.6 s on this fast machine. The
   UI (plots, meters, buttons) freezes for that long, and longer on a field laptop.
7. **Impact:** periodic hiccups during a show; trust in the live display suffers.
8. **Resolution:** collect on the UI thread, write on a worker thread, skip if a write is still running.

### AUD-19 — IR reflection list flooded by diffuse-tail peaks
1. **Severity:** MEDIUM. **Module:** DSP / IR analysis.
2. **Environment:** [SIM-O] S27. Direct sound + reflections at +5/+12/+25 ms (−6/−10/−15 dB), diffuse tail at −35 dB,
   RT 0.8 s, noise −70 dB.
3. **Expected:** three reflections.
4. **Actual:** the three real ones are exact (+5.00 ms −6.0 dB, +12.00 ms −10.1 dB, +25.00 ms −14.7 dB). They are
   mixed in a list of 20 with 17 diffuse-field peaks between −25 and −28 dB.
5. **Impact:** the engineer cannot tell which entries are discrete reflections worth treating.
6. **Resolution:** a reflection must stand out from the local ETC energy by a prominence margin (default 12 dB),
   which a diffuse field statistically almost never does.

### AUD-20 — No measurement-quality warnings
1. **Severity:** MEDIUM. **Module:** TF engine, TF page, capture.
2. **Environment:** [SIM-O] S25; [CODE].
3. **Steps:**
   1. Measure with an uncompensated delay of 60–120 ms (FFT 8K).
   2. Capture.
4. **Expected:** a clear "low coherence — find the delay / check noise" warning; a capture flags its poor quality.
5. **Actual:** mean coherence falls to 0.27 and 0.12, shown only as a small number in the status line. The capture is
   stored silently.
6. **Impact:** bad measurements are captured and EQ'd against, especially by less experienced operators.
7. **Resolution:**
   - An amber low-coherence banner, with a find-delay hint when the delay finder sees a clear peak.
   - A quality note in the capture result, and in the trace's notes.

### AUD-21 — Device page keeps showing the last level of a lost input
1. **Severity:** LOW. **Module:** app / Devices page. **Environment:** [UI] screenshot with `--demo-fault unplug@11`.
2. **Actual:**
   - The channel meters of the lost device are dimmed but keep their last numeric level (−29.8 dBFS).
   - The generator reference keeps −29.9 dBFS after its output was lost.
3. **Resolution:** show "lost" instead of a number, and treat the tap of a lost output as disconnected.

### AUD-22 — Outdated drift note on the Devices page
1. **Severity:** LOW. [UI]
2. **Actual:** the page says cross-device TFs "re-find their delay (tracking) to follow the drift". Since round 1
   the drift is measured and compensated.
3. **Resolution:** correct the text.

---

## Part D — Missing professional features

| ID | Missing | Why it matters in the field | Priority |
|---|---|---|---|
| R2-D1 | **Alignment toolkit** (detail below) | Main/sub, main/fill and main/delay alignment are the core of a system tune (tests B–D). Today the engineer overlays two curves and guesses; S24 shows a well-defined optimum (+8.00 ms, normal polarity, flat sum) that the tool could compute | HIGH |
| R2-D2 | **Trace panel on the TF and RTA pages**: show/hide, select, offsets, sum and difference without changing page | Comparing traces is the most frequent action in a tune | HIGH |
| R2-D3 | Unwrapped phase view | Reading LF phase slopes and crossover phase | MEDIUM |
| R2-D4 | **Measurement presets** (named TF/RTA configurations: "Mains MTW 1/24", "Sub 64K 1/12, finder 20–150 Hz") and **global generator presets** | Switching from mains to subs in one click instead of six settings | MEDIUM |
| R2-D5 | **SPL log viewer**: open a stored log, chart LAeq/LAFmax per interval with events and outages | Post-show review and complaint handling without exporting first | MEDIUM |
| R2-D6 | PNG export of any plot | Reports and messages to the client | LOW |
| R2-D7 | Spectrograph scroll-back, delta cursor, scalloping-free tone readout, output line-check sequencer, large-type mode | Convenience at a gig | LOW |

The R2-D1 toolkit covers:
- delay, gain and polarity offsets on captured traces;
- predicted complex sum of two traces;
- phase-difference view;
- a calculation that finds the delay and polarity giving the best sum over a chosen crossover band.

---

## Part E — DSP accuracy assessment

**Verified correct:**

| Area | Result | Source |
|---|---|---|
| TF accuracy at 44.1/48/96 kHz | 0.000 dB / 0.00° | S20 |
| Buffer sizes 64–4096 | 0.000 dB | S21 |
| 8-channel mapping | Exact | S22 |
| SPL linearity over 80 dB | ±0.00 dB | S23 |
| Leq energy averaging | −12.97 dB, exactly as computed | S23 |
| L10/L50/L90 | Within 0.05 dB | S23 |
| F and S time weighting | 34.7 / 4.34 dB/s | S23 |
| Polarity detection | Inversion reported, phase 179.2° after delay compensation | S25 |
| Reflection timing and level | Within 0.01 ms and 0.3 dB for the real reflections | S27 |

**Verified errors:**
- **Invalid averaging behaviour (AUD-17).** The FIFO layouts of the cross- and auto-spectra differ, so `H` and γ²
  are computed from different frame sets. γ² is clamped to 1, which hides it.
- **Reflection detection without a prominence criterion (AUD-19).**

**Unverified concerns** (not tested, listed for follow-up):
- IR measurements across two devices are not drift-compensated (round-1 D-8).
- The ±2 dB scalloping on Hann-window tone readings is a window property, not an error.

**Unsupported standards:** AES75 / M-noise and the ST 2095-1 pink-noise sequence (round-1 D-7).

---

## Part F — Workflow improvements

1. **Sub alignment in one view.**
   1. Capture the main.
   2. Capture the sub.
   3. Press *Align*: AETHER proposes the delay and polarity and shows the predicted sum and the phase difference.
   4. *Apply* writes the offset to the trace.
   5. The engineer types the same delay into the processor and re-measures the combined system to confirm.
2. **Compare without leaving the page.** A trace strip on the TF page lets you tick traces on and off, set their
   offsets, and form a sum or difference.
3. **Presets per task.** Choose "Subwoofer", and the FFT, smoothing, finder band and range change together.
4. **Bad measurements announce themselves.** An amber banner says *low coherence — find the delay*, and captures
   carry a quality note.
5. **Post-show SPL review** happens inside AETHER.

---

## Part G — Performance (measured)

| Measurement | Result | Source |
|---|---|---|
| Analysis load, 1 MTW TF at 44.1/48/96/192 kHz | 9.2 / 11.3 / 22.0 / 43.1 % (inflated by the concurrent soak; without it: 5.5 / 5.9 / 10.4 / 15.5–18.0 %) | [SIM-E S20] |
| Buffer sizes 64–4096 | 0 overflows, 0 xruns, latency 1.3–85.3 ms | [SIM-E S21] |
| 500-trace session | Save 0.59 s (106.6 MB), load 2.6–3.1 s, average of 100 traces 26–124 ms | [SIM-O S26] |
| Two-hour monitoring soak of this build (4 RTA + 4 TF + 2 SPL, 1 s logging) | See the notes below the table | [SIM-E S18], [field_audit/soak_2h_round2.txt](field_audit/soak_2h_round2.txt) |

Two-hour soak, 00:20–02:20:
- **Glitches:** 0 input overflows and 0 output xruns in 7200 s.
- **Accuracy:** the TF median held −6.018 to −6.023 dB throughout (true −6.02).
- **Logging:** 14 412 SPL records, 2 per second with no gap.
- **Memory:** after warm-up, the minimum in every 20-minute window was 197.3–197.4 MB. Peaks of 240–260 MB recur
  throughout and do not grow.
- **CPU:**
  - Analysis load was about 28 % (process 0.55 cores) until minute 95. From then to the end it was about 70 %
    (1.45 cores), with no glitch or lost record.
  - No build or test was running at that point, and the System event log shows no power event. The cause was not
    found.
  - A flat 2.6× step suggests a lower clock or efficiency cores rather than growth inside AETHER, but that is
    unverified.
- **Shared machine:** builds and tests ran alongside between minutes 45 and 75.

---

## Part H — Prioritized backlog

| # | Pri | Problem | Solution | Module | Complexity | Benefit | Acceptance criteria | Depends on |
|---|---|---|---|---|---|---|---|---|
| 1 | P0 | AUD-17 averaging mismatch | Common FIFO slot layout for all averagers of an accumulator | DSP | S | Correct TF | S20b: every FIFO/FFT combination at 48 and 192 kHz within 0.01 dB; regression test | — |
| 2 | P1 | R2-D1 alignment toolkit | Trace offsets, complex sum, phase difference, alignment calculation (delay + polarity over a band) | DSP, data, app | L | System tuning | S24: proposed delay within 0.05 ms of the exact optimum; predicted sum matches the exact sum within 0.1 dB | 2 |
| 3 | P1 | R2-D2 trace panel on TF/RTA | Trace strip with visibility, offsets, sum/difference, align | app | M | Speed | All alignment steps possible without leaving the TF page | 2 |
| 4 | P1 | AUD-20 quality warnings | Low-coherence banner and capture quality note | engine, app | S | Fewer bad captures | S25 conditions raise the banner; capture reports low coherence | — |
| 5 | P2 | AUD-18 autosave stall | Write on a worker thread | app | S | Smooth UI | UI thread spends < 50 ms per autosave with 500 traces | — |
| 6 | P2 | AUD-19 reflection flood | Prominence criterion (12 dB over local ETC energy) | DSP | S | Clear reflection list | S27: exactly the 3 real reflections | — |
| 7 | P2 | R2-D4 presets | Built-in and user TF/RTA presets; global generator presets | app, data | M | Speed | One click switches FFT, smoothing, finder band and range | — |
| 8 | P2 | R2-D3 unwrapped phase | Option on the phase plot | app | S | Phase reading | Unwrapped curve continuous across ±180° | — |
| 9 | P2 | R2-D5 SPL log viewer | Load a stored log; chart intervals, outages and events | app | M | Post-show review | Stored log shows the same values as its CSV export | — |
| 10 | P3 | R2-D6 plot export | Save any plot as PNG | app | S | Reports | PNG matches the screen | — |
| 11 | P3 | AUD-21/22 device page | Lost meters show "lost"; drift note corrected | app | XS | Clarity | Screenshot after unplug | — |
| 12 | P3 | Round-1 #17 tracking cost | Shorter search blocks while tracking | engine | S | Capacity | Tracking accuracy unchanged; fewer CPU-seconds | — |

## Top 5 improvements before field use

1. **Fix the averaging mismatch (AUD-17).** A transfer function that is wrong with perfect coherence is
   disqualifying.
2. **Alignment toolkit with in-page trace panel (R2-D1, R2-D2).** This turns AETHER from a curve viewer into an
   alignment instrument.
3. **Measurement-quality warnings (AUD-20).** Make bad measurements announce themselves.
4. **Measurement presets (R2-D4).** Mains-to-sub switching in one action.
5. **Smooth UI with large libraries and an in-app SPL log viewer (AUD-18, R2-D5).**

---

## Round 2 fix verification

Retested on 3 December 2026 with the same scenarios. The raw output is in
[field_audit/round2_after.txt](field_audit/round2_after.txt).
- **Regression tests:** changes that can be tested without the UI have a regression test in
  `tests/test_field_audit.cpp`, the last column of the table. Eighteen of the suite's 70 test cases are field-audit
  tests, and all 70 pass. Each test was confirmed to catch its bug where that was possible:
  - **AUD-17:** the old layout was put back temporarily; all four checks failed, and they pass with the fix.
  - **R2-D3:** the test runs the old method alongside and shows it failing.
  - **AUD-24:** the test failed on the old engine code (2.61 %).
- **UI checks:** UI features were checked in hidden-render screenshots driven by new test aids. They use the virtual
  test cable or synthetic traces only, with a test-only workspace and library: `--demo-align`, `--demo-diff`,
  `--demo-unwrap`, `--demo-log`, `--demo-cal`, `--demo-tone <Hz>`, `--demo-preset <name>`, `--demo-capture <s>`,
  and `--demo-fault flap|misdelay|unplug|refcut@N`. The `--demo-align` traces behave like real 16-average H1 captures:
  each has an output noise floor 48 dB below its passband, so a source's phase outside its band is noise.

| ID | Change | Retest: before → after | Regression test | Status |
|---|---|---|---|---|
| AUD-17 | One FIFO layout for every averaged quantity of a TF accumulator, sized for the largest element | S20b at 48 kHz: MTW FIFO 32 0.88 → 0.000 dB; FFT 32K FIFO 32 3.37 → 0.003 dB; FFT 64K FIFO 16 up to 4.66 → 0.004 dB. S20 at 192 kHz: 6.27 → 0.000 dB, coherence 1.0000 | AUD-17 (fails on the old layout) | **Fixed** [SIM-E] |
| AUD-18 | Autosave: workspace copied on the UI thread, written on a worker thread, never two writes at once; exit waits for a running write | S26: UI-thread cost per autosave 601 ms → 7.4 ms (500 traces) | — (threading; code + timing) | **Fixed** [SIM-O, CODE] |
| AUD-19 | Reflections must stand 12 dB above the local median ETC on both sides | S27: 20 entries (17 false) → exactly the 3 real reflections (+5.00/−6.0, +12.00/−10.1, +25.00/−14.7) | AUD-19 | **Fixed** [SIM-O] |
| AUD-20 | Amber LOW COHERENCE banner after 3 s below 60 %, naming the delay mismatch when the finder disagrees; captures add a quality note and say so | UI with `misdelay@4`: "LOW COHERENCE — … mean 13 % … The delay finder last found 1.516 ms but 60.000 ms is applied…". Capture through the Space-key call (`--demo-capture 9`): "Captured, but coherence is low (13 %, 100 Hz-10 kHz): check the delay (F), noise and level"; without the fault: "captured, no quality warning" | — | **Fixed and verified** [UI] |
| AUD-21 | Lost inputs show LOST instead of a frozen level; the generator reference counts as disconnected when its output is lost | UI after `unplug@11`: "Generator (reference) LOST", "cable 1 LOST", "cable 2 LOST" (was −29.9/−29.8/−35.6 dBFS) | — | **Retested, fixed** [UI] |
| AUD-22 | Devices-page drift note corrected | UI: new text shown | — | **Retested, fixed** [UI] |
| AUD-13 (round 1) | Device list refreshes itself on device events; the header shows when and why | UI: "9 devices · updated 01:02:41 (page opened)" → after unplug "8 devices · updated 01:02:43 (device change)" | — | **Retested, fixed** [UI, simulated hot-plug] |
| AUD-14 (round 1) | Calibration method and date on SPL tiles | UI with `--demo-cal 120`: "cal: manual · 03 Dec 2026 00:31", dB SPL | — | **Retested, fixed** [UI] |
| R2-D1 | **Alignment toolkit.** Delay/gain/polarity offsets on TF traces; *Find alignment* (delay and polarity over a band, efficiency against a perfect sum, next-best periodic solution); *Apply to B*; *Predicted sum* and *Difference A/B* traces | S24: delay the main by +8.000 ms (exact optimum +8.00), polarity normal, 100.0 % (sub captured at 33 ms on 16K bins, main at 20 ms on 1/24 oct). UI with `--demo-align`: predicted sum flat at 0 dB; main, aligned sub and sum fall on one phase curve | R2-D1 (exact delay; an inverted sub is detected; predicted sum flat within 0.05 dB) | **Implemented and verified** [SIM-O, UI] |
| R2-D1 | Common time base for TF traces (default on); a trace's phase is hidden 40 dB below its own peak | UI: the phase of traces captured with 20 and 33 ms is comparable; before, the sub's phase was an unreadable wrapped mess | — | **Implemented** [UI] |
| R2-D1b | Difference A/B: the phase is drawn where the difference's coherence (from both inputs) is ≥ 30 %, not by its level. It is never moved onto the common time base, and in the unwrapped view it is anchored on its own | Found in the final review with `--demo-align --demo-diff`. Before: phase hidden from 25 to 400 Hz, the crossover region, and drawn only above 600 Hz as noise; once shown, it carried a false 20 ms slope. After: about 0° from 20 to 400 Hz in both views, as aligned LR4 sources should be; noise hidden | — | **Fixed and verified** [UI] |
| R2-D2 | *Captured traces* panel and *Align two sources* panel on the TF page | UI screenshots | — | **Implemented** [UI]; interactive use not exercised |
| R2-D3 | Unwrapped phase view. Only points with signal are unwrapped: within 40 dB of the curve's peak, coherence ≥ 30 %. The first captured trace (or else the first live curve) is anchored within ±180° at 1 kHz. Every other curve is shifted by whole turns to overlap it where both have signal | The retest found the first version wrong on realistic data. It unwrapped through a sub's out-of-band noise and anchored at 1 kHz, where the sub has no output. That put the sub's phase a whole number of turns away from the main's in **5 of 5** simulated captures. After the fix: in-phase sources overlap within 1° through the crossover in all 5. UI with `--demo-align --demo-unwrap` (captures with a measurement floor): main, aligned sub and sum on one continuous curve; the wrapped view is unchanged | R2-D3 (the old method fails it) | **Fixed and verified** [SIM-O, UI] |
| R2-D3b | Coherence of a predicted sum or difference is derived from both inputs' signal-to-noise ratios. Before, it was the weaker input's coherence | Found in the R2-D3 retest. The old rule gave the predicted sum the sub's coherence (6 %) above 500 Hz, where the main alone carries the sum; that also hid the sum in the unwrapped view. After: about 100 % across the band (UI, `--demo-align`) | R2-D3b | **Fixed and verified** [SIM-O, UI] |
| R2-D4 | Six built-in TF presets (mains, subwoofer, front fill, delay tower, room LF, quick look) and user presets, global; generator presets global (a session adds its own) | UI with `--demo-preset "Subwoofer: 64K FFT, 1/12 oct"`, through the same call as the preset box: the engine switched from MTW, no smoothing and the full-range finder to FFT 65536, FIFO 8, 1/12 oct, finder 20–150 Hz ±1 s | — | **Implemented and verified** (apply path) [UI]; the click itself and user-preset saving not exercised |
| R2-D5 | Stored SPL log viewer: summary, coverage, integrity, events, LAeq/LAFmax chart with gaps; log list in local time | UI with `--demo-log --demo-fault flap@3`: "1 input outage(s), 3.1 s without audio · hash chain verified", events start / input-lost / input-restored / stop, chart with the gap | — | **Implemented and verified** [UI] |
| R2-D6 | *PNG* button on every plot (saves the plot image) | Button visible on all plots; file dialog not exercised | — | **Implemented, not retested** |
| #12 | Tracking and drift probes use a 1.25 × range search block instead of 3 × | Engine tests and S19 still pass | existing | **Implemented** |
| AUD-23 | Engine lists (RTA, TF) refresh whenever an engine's state changes, not only when a banner changes | UI with `--demo-tone`: a live RTA engine was labelled NO DATA with 57 frames in its readout and no banner; after: no label. TF list also checked | — | **Fixed and verified** [UI] |
| AUD-24 | With harmonic analysis on, the RTA also averages a Blackman-Harris spectrum (−92 dB sidelobes) and analyses that, unless the display window already is Blackman-Harris | Clean −30 dBFS tone half a bin off, Hann display: THD+N 2.250 % → 0.005 % (UI); engine test −20 dBFS: 0.0047 % | AUD-24 (2.61 % on the old code) | **Fixed and verified** [SIM-E, UI] |
| AUD-25 | Reported by the user: the RTA lags above FFT 2048, badly from 16384. A new spectrum came only every FFT × (1 − overlap) samples: 171 ms at 16K, 0.68 s at 64K, 1.4 s at 128K. Now at least every 40 ms at any size: more overlap, same window and resolution. A frame that arrives too soon after a publish is published shortly after, not dropped. LA/LC weightings are precomputed; they were recomputed per bin on every publish. The RTA sends at most about 4000 points per curve to the plot. The readout shows the window length, which is the inherent time smear | Engine: 16K/64K/128K at 50 % went from about 12/3/1.5 to 23.5/23.5/24 spectra per second, levels unchanged. S14 analysis load: 1 RTA 32K 4.0 → 5.2 %; 8 RTA + 8 TF + 4 SPL 43.0 → 36.8 % ([field_audit/s14_rta_rate.txt](field_audit/s14_rta_rate.txt)) | AUD-25 | **Fixed and verified** [SIM-E, UI: FFT 16384 readout "window 341 ms · 242 frames" after about 10 s, about 24 spectra/s; the old rule gave about 6/s] |
| R2-D7 (part) | Tone level in the RTA readout: power of the fundamental's whole spectral peak, independent of where the tone falls between bins | UI with `--demo-tone 1000.488`: "tone −30.00 dBFS" for the −30 dBFS generator; the Hann line peaks about 1.4 dB lower. Unit test: within 0.02 dB at 5 bin offsets for Hann, Blackman-Harris and flat-top | R2-D7 | **Implemented and verified** [SIM-O, UI] |

### Defects found while retesting

These five were not in the pre-fix report (Parts A–H). They turned up while the fixes and new features were
retested:
- **AUD-23, AUD-24 and R2-D1b** were seen in the application and reproduced before they were fixed.
- **R2-D3's first version** was shown failing in simulation.
- **R2-D3b** follows directly from the old rule. Its effect was computed, not rendered, before the change.

**R2-D3, first version — unwrapped phase put band-limited sources whole turns apart.** Severity MEDIUM, alignment
workflow.
- **Cause:** the first unwrapped view unwrapped every point and then anchored at 1 kHz. A captured sub has only
  noise above about 300 Hz, so the unwrap ran through random phase and the anchor sat in noise.
- **Effect:** the sub's visible phase landed a random number of turns from the main's. In 5 of 5 simulated captures
  it was a whole number of turns away, so phase tracking through the crossover could not be read.
- **Why the first retest missed it:** the demo traces had no noise, so the screenshot looked right. The demo now
  has an H1-like measurement floor.

**R2-D1b — the Difference A/B trace showed its phase in the wrong place and with a false slope.** Severity MEDIUM,
alignment workflow. The difference trace is a ratio, but it was drawn like a captured source, which broke it in two
ways:
- **Hidden where it matters:** its phase was hidden 40 dB below its own peak. A/B peaks where B has no output (+60 dB
  of noise), so the crossover region, where A/B is near 0 dB, was hidden and only the noise was shown.
- **False slope:** on the common time base it was shifted by its stored delay (0 ms) minus the base trace's, which
  is meaningless for a ratio. That added a 20 ms phase slope in the demo.

The demo had only exercised the predicted sum, so neither problem was visible before.

**R2-D3b — predicted-sum coherence was the weaker input's.** Severity LOW. Wherever one source is out of band, the
sum was marked as noise, about 6 % coherence, although the other source fully carries it there.

**AUD-23 — stale NO DATA label in the engine lists.** Severity LOW. Module: app (RTA and TF controllers).
- **Cause:** the list's state was computed when QML read the list, but the list was re-read only when the banner
  alerts changed.
- **When:** an engine created before the UI's first update tick, for example at start-up or workspace restore, was
  read as "no data". If live data was already arriving by that first tick, no alert changed and the label stayed.
- **Effect:** a live analyser looks dead, which undermines the trust indicators.

**AUD-24 — RTA THD+N limited by the display window.** Severity MEDIUM. Module: engine (spectrum).
- **Cause:** the harmonic analysis ran on the display spectrum. With the default Hann window, a tone between bins
  leaks about −31 dB of its power outside the ±2-bin lobe that is counted as the fundamental.
- **Effect:** a digitally clean tone read THD+N 2.2–2.6 %. A technician checking an amplifier or DI box with a sine
  would blame the device under test. THD alone was correct (0.000 %).

**Soak of the near-final build** (30 min, S18, before AUD-25): 0 overflows, 0 xruns; SPL records 2 per second;
memory 184.5 → 208.5 MB with the last third flat at 207–208 MB; process CPU 0.35–0.42 cores against 0.55 before
round 2. The load peak of 97 % fell while builds ran alongside
([field_audit/soak_30min_round2_final.txt](field_audit/soak_30min_round2_final.txt)). AUD-25 changed the RTA engine
afterwards; its cost is measured in S14 above, and no long soak has run on it yet.

**Still open after round 2:**
- **Needs interaction:** keyboard shortcuts, the preset box click and user-preset saving, and the PNG save dialog
  need someone at the keyboard. This machine allows no input injection. The calls behind them were exercised where
  possible: preset apply and capture.
- **Remaining features:** R2-D7 items other than the tone readout: spectrograph scroll-back, delta cursor,
  line-check sequencer, large type.
- **Unexplained:** the CPU step at minute 95 of the two-hour soak (Part G).
- **Real hardware:** everything in Part B marked Untested.

**Readiness after round 2:**

| Use | Before round 2 | After round 2 | Still needed |
|---|---|---|---|
| Basic system checks | Yes, with care | Yes | Real-hardware validation |
| Small-event system alignment | Not reliably | Yes, in simulation: correct TF at all FIFO/FFT settings, alignment calculation, quality warnings, presets | A real tune with a measurement microphone; Smaart side-by-side |
| Professional live-sound work | No | Candidate for supervised field trials | Field trials on real PA systems; operator feedback on the new panels |
| Demanding system engineering | No | Not yet | Real-hardware validation of every module, multi-hour soak on real devices, MSVC/ASIO builds |
