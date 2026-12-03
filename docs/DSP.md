# DSP reference

Definitions of every calculation in `aether_dsp`, the conventions they share, and their known limitations.
Unit tests in `tests/` check each item against analytic results (see the test names in brackets).

## Conventions

- **Level scale (AES17)**: a full-scale sine (peak 1.0) reads **0 dBFS**. RMS levels are
  `10·log10(mean square / 0.5)`; peak levels are `20·log10(|x|max) + 3.01 dB`, so a sine's peak level sits 3.01 dB
  above its RMS level. Calibrated levels are `dB SPL = dBFS + offset`.
- **FFT**: forward unnormalised, `X[k] = Σ x[n]·e^(−j2πkn/N)`; inverse normalised by `1/N`. Backends: KissFFT
  (double, default) and a radix-2 reference implementation; the tests require both to agree to `1e-12·N·max|X|`
  [fft].
- **Power spectrum (Parseval)**: `P[k] = c_k·|X[k]|² / (N·Σw²)`, `c_k = 1` at DC and Nyquist, 2 elsewhere. `Σ P[k]`
  equals the mean square of the signal for noise and for tones, so band powers and broadband levels are sums [spectrum].
- **Line (narrow-band) display**: `P[k]·ENBW`, ENBW = `N·Σw²/(Σw)²` bins, so a stationary sine reads its true level
  when it falls on a bin. Off-bin tones lose up to the window's scalloping loss (Hann −1.42 dB, flat-top < 0.02 dB).

## Windows

Periodic (DFT-even) Hann, Hamming, Blackman, Blackman-Harris (4-term, −92 dB), Nuttall, flat-top (5-term), Kaiser
(β, default 9), Tukey (α, default 0.25), Bartlett, rectangular. ENBW and coherent gain match published values
(Hann 1.5 bins, Blackman-Harris 2.0044 bins) [window].

## Tone level and harmonic distortion

`analyzeHarmonics` works on a Parseval-normalised power spectrum:
- **Fundamental:** the strongest component, or the one nearest a given frequency.
- **Tone level:** the summed power of the fundamental's whole main lobe (±2 bins for Hann, ±4 for Blackman-Harris).
  Unlike a single spectral line, it does not depend on where the tone falls between bins: within 0.02 dB at any
  offset for Hann, Blackman-Harris and flat-top. The line level of an off-bin tone can be up to 1.42 dB low (Hann).
- **THD:** `sqrt(Σ P_h / P_1)` over harmonics 2…N, each the power of its own lobe.
- **THD+N:** `sqrt((P_total − P_1) / P_1)`, with `P_total` integrated over the analysis band.

**Leakage counts as noise in THD+N.** A window's leakage outside the fundamental's lobe is counted as noise. With
Hann (first sidelobe −31 dB, slow decay), a clean tone half a bin off reads about 2.5 % THD+N. The RTA therefore
analyses a separately averaged Blackman-Harris spectrum (sidelobes −92 dB) whenever harmonic analysis is on, unless
the display window is already Blackman-Harris. A clean tone then reads about 0.005 % THD+N (field audit AUD-24).

## Field assistants (`assist.hpp`)

**Ring-out** (`findRingingPeaks`) works on the narrowband line levels:
- **Candidates:** local maxima within 60 Hz–16 kHz.
- **Prominence:** level minus the mean level within ±1/3 octave, leaving out ±3 bins around the peak (prefix sums,
  so the cost is O(1) per peak). A candidate is listed from 10–12 dB of prominence, the user's threshold.
- **Frequency:** parabolic interpolation on the dB values of the three top bins.
- **Merging:** peaks closer than 1/12 octave count once, keeping the most prominent.
- **Persistence:** the app tracks how long a peak has been present (1/24-octave buckets); 2 s or more is flagged.
- **Verified:** three tones in 16 averaged frames of white noise are found within 0.3 bin. Averaged noise alone
  raises no peak.

**EQ suggestion** (`suggestEq`) works on the deviation = measured − target, smoothed to 1/6 octave, with the target
aligned to the trace's level:
1. **Greedy pick:** take the largest remaining deviation and measure its width at half height.
   - A dip narrower than ½ octave, or within ½ octave of one already left alone, is a cancellation. It is masked out
     to where it fades below 1 dB and is reported, not boosted.
   - Otherwise a bell (analog prototype, the usual parametric form) starts with gain = −deviation (cut ≤ 12 dB,
     boost ≤ 3 dB) and Q from the width: Q = √(2^BW)/(2^BW − 1).
2. **Refinement:** centre (1/24-octave steps), Q and gain are refined by a coordinate search. The error is scored
   over a fixed ±2 octaves around the problem; scoring around the moving centre would let a band drift away from the
   error it should fix.
3. **Joint passes:** each band is re-fitted against what the others leave. Same-direction bands closer than 1/6
   octave are merged, and bands under 0.5 dB dropped.
4. **Guard:** no boost is ever centred within ½ octave of a cancellation that was left alone.

Verified: +6 dB @ 250 Hz Q 2, +4 dB @ 2.5 kHz Q 4 and −3 dB @ 8 kHz Q 0.7 are recovered as three bands (−6.0,
about −4, +3.0 capped). A −15 dB Q 12 notch at 1 kHz is left alone. The residual outside the notch is 0.13 dB rms.

## Fractional-octave bands

IEC 61260-1 base-ten system: `G = 10^(3/10)`; mid-band `1000·G^(x/b)` for odd `b`, `1000·G^((2x+1)/(2b))` for even
`b` (so 1 kHz is a band edge for 1/6, 1/12, 1/24, 1/48); edges `f_m·G^(∓1/(2b))`. Nominal labels use the R10
series for 1/1 and 1/3 octaves and three significant figures otherwise. Ranges are given in nominal frequencies.

Banding from an FFT treats bin `k` as covering `[(k−½)Δf, (k+½)Δf)` and adds each bin's power weighted by its
fractional overlap with the band — total power is preserved. A band narrower than two bins is flagged
*under-resolved*: the FFT cannot resolve it and the value is an interpolation. Use a larger FFT for low bands.

## Frequency weighting (IEC 61672-1)

Analytic curves from the standard's pole frequencies (20.598997, 107.65265, 737.86223, 12194.217 Hz), normalised to
0 dB at 1 kHz; they reproduce the standard's table to ±0.05 dB [weighting].

The time-domain filters (used for Fast/Slow, peak and Leq) are bilinear designs. f1–f3 are pre-warped at their own
frequencies; the f4 low-pass pair is scaled so the digital magnitude equals the analog one at 8 kHz (or 0.2·fs).
Measured error at 44.1/48/96 kHz: < 0.1 dB up to 2 kHz, < 0.3 dB to 8 kHz, within IEC 61672-1 class 1 acceptance
limits at 10, 12.5 and 16 kHz. Above ~16 kHz at 44.1/48 kHz the digital filters fall faster than the analog curve.

Custom weighting / target curves are `(frequency, dB)` points interpolated linearly in dB against log frequency
and held flat outside their range.

## Averaging

Time averaging of spectra (`SpectralAverager`). The averaged quantity determines the meaning: averaging power
spectra is power (RMS) averaging; averaging cross-spectra is vector averaging.

| Mode | Definition | Notes |
|---|---|---|
| None | last frame | |
| FIFO | mean of the last M frames | M as a count or derived from a time span ("time-based"). When M exceeds the memory budget, frames are summed in groups of `g = ceil(M/S)` (S ≤ 64 slots): the window then spans M to M+g−1 frames. The running sum is recomputed every 4·S pushes to cancel rounding drift. All averagers of one transfer-function accumulator (`Gxx`, `Gyy`, `Gxy` and the polar quantities) share one slot layout, sized for the largest element type. Otherwise the cross- and auto-spectra can cover different frames, and `H = Gxy/Gxx` becomes a ratio of averages over different frames. Field audit AUD-17 measured up to 6.3 dB of error at 192 kHz this way, with coherence still at 1.000. |
| Exponential | `A_n = a·F_n + (1−a)·A_{n−1}`, `a = 1 − e^(−hop/τ)` | Until `1/a` frames have been seen the cumulative mean is used, so the average starts unbiased instead of ramping up from zero. |
| Infinite | cumulative mean since reset | |

Averaging several responses at one frequency (stored-trace averaging, spatial averaging, live multi-engine
averaging) — `averageResponses`:

| Type | Magnitude | Phase | Behaviour |
|---|---|---|---|
| Power | `sqrt(mean |H_i|²)` | arg Σ |H_i|²e^{jφ_i} | energy average; dominated by the loudest inputs, fills notches |
| Linear | `mean |H_i|` | arg Σ |H_i|e^{jφ_i} | |
| Polar (dB) | `mean(20·log10 |H_i|)` | arg Σ e^{jφ_i} | geometric mean; robust against deep notches at single positions |
| Complex (vector) | `|mean H_i|` | arg mean H_i | phase differences between inputs reduce the magnitude (deliberately: shows what sums coherently) |
| Coherence-weighted | dB mean weighted by `w_i = γ²_i/(1−γ²_i)` | arg Σ w_i e^{jφ_i} | `γ²/(1−γ²)` is the inverse relative variance of an H1 estimate; inputs with poor coherence count less. Coherence clamped to [1e-4, 1−1e-4]. |

Spectrum traces have no phase or coherence: only Power, Linear and Polar (dB) apply to them.

## Transfer function

Per frame, reference `x` (system input) and measurement `y` (system output) are windowed (Hann by default) and
transformed. Averaged auto- and cross-spectra `Gxx = |X|²`, `Gyy = |Y|²`, `Gxy = X*·Y` give

- `H1 = Gxy / Gxx` — unbiased by noise on the measurement channel [transfer: "Coherence reflects measurement noise"];
- magnitude-squared coherence `γ² = |Gxy|² / (Gxx·Gyy)`; with single-frame "averaging" γ² is 1 by definition, so
  coherence is only meaningful with averaging (or frequency smoothing).

A pure delay `y(t) = x(t−T)` gives `H = e^(−j2πfT)`: negative phase slope, group delay `+T`. Delay compensation
delays the reference: the integer part is applied in the time domain (frames stay aligned), the fractional rest
as a phase rotation `e^(+j2πfτ)`. Changing the integer delay resets the averages (frames with different alignment
must not be mixed). Polarity inversion multiplies H by −1.

**Polar TF averaging** averages per-frame `20·log10|Y_i/X_i|` and the unit phasor of `X_i*·Y_i` separately;
coherence is always computed from the vector-averaged spectra.

**Smoothing** (`FractionalOctaveSmoother`, 1/48 … 1/1 octave) averages over `[f·2^(−1/2b), f·2^(1/2b)]` with
cell-overlap weights via prefix sums (O(N)). It is applied to `Gxx`, `Gyy` and `Gxy` (real and imaginary parts)
**after** delay rotation, then H and γ² are formed — so the smoothed magnitude, phase and coherence stay
consistent and smoothing does not bias the phase of a delayed response.

**Group delay** is `−dφ/dω` from `arg(H[i+1]·conj(H[i−1]))` on the actual frequency grid (insensitive to phase
wrapping). Per-bin values are noisy: the derivative spans only two bins. Read group delay from smoothed data, after
compensating the delay. Without compensation, a 2 ms path at 20 dB SNR gives about 1 ms of scatter between 1 and
2 kHz with FFT 16K, FIFO 8; the estimator itself is exact on analytic data.

**Multi-time-window (MTW)**: FFT sizes from ≈0.68 s (32768 at 48 kHz, scaled with fs) halving down to 128 samples.
Window k is used from the previous crossover up to `f = 30·fs/N_{k+1}`, so the relative bin spacing is ≤ 1/30
(≈1/21 octave) at every crossover and finer above. All windows average over the same time span (the FIFO length
is given in frames of the longest window). Frames are aligned to multiples of each window's hop on the absolute
sample index, so engines with identical settings process identical frames (synchronised engines).

**Live impulse response**: `h = IFFT(Gxy / (Gxx + ε))` from the longest window, `ε = 1e-9·mean(Gxx)` to regularise
bins without reference energy; t = 0 at index N/2. It is recomputed at most 5 times a second (a 32K inverse FFT
per publish was 80 % of a TF engine's cost).

**Signal gate**: every frame is split into quarters, and the RMS of each quarter is compared with the gate (default
−90 dBFS, per engine). If any quarter of the reference or the measurement is below it, the frame is not averaged.
- **Why quarters:** a pulled cable, a muted source or a dropout would otherwise corrupt every averaging mode. Frames
  that straddle the dropout edge are caught too.
- **Flags:** after 0.3 s of gated frames while audio keeps arriving, the result is flagged *reference lost* or
  *measurement lost*, and the averages stay at the last valid data.
- **Stale:** a result is *stale* when no audio has arrived for 1 s.
- **Limitation:** a disconnected input whose noise floor is above the gate is not detected. Raise the gate for such
  interfaces.

**Clock drift (reference and measurement on different devices)**:
- **Mapping:** channels of different devices are mapped through system-clock anchors at the nominal rate.
- **Why it matters:** an unsynchronised second clock makes the true delay change linearly with time, so vector
  averaging smears and the high frequencies collapse (20 ppm: −2.3 dB and coherence 0.57 at 5–10 kHz within seconds,
  worse with time).
- **Estimating the drift:** in cross-clock mode the engine runs the delay finder every 2 s on 1.4 s blocks. It then
  fits a line through the confident estimates of the last ≤ 60 (two passes, residual outliers > 0.25 ms removed):
  slope = drift. At least 4 estimates over 6 s are required.
- **Compensating it:** each frame's reference read position gets the accumulated drift. The integer part goes on the
  read index; the fractional part is a per-frame rotation of the cross-spectrum,
  `Gxy·e^(+j2πkd/N)` (`TransferAccumulator::addFrame(..., refDelaySamples)`).
- **Anchoring:** the drift offset is anchored where the applied delay was measured. Slope updates keep the offset
  continuous.
- **On the first estimate** the averages restart, because frames averaged before it were smeared.
- **After a jump:** an estimate more than 1 ms off the drift line (for example a device reconnected and its timeline
  was re-anchored) restarts the estimation; the delay then has to be found again.
- **Tracking:** in this mode, delay tracking compares new estimates with the predicted delay (setting + drift)
  instead of the raw values.
- **Verified** (simulated through the engine with a second virtual clock and sinc resampling) at 0, +20 and
  −50 ppm: estimates within 0.3 ppm after 15 s, and 5–10 kHz within 0.01 dB with coherence 1.000.

## Delay finder

`h = IFFT(W(f)·Gxy/Gxx)` from one long frame (zero-padded to 2× so the correlation is linear, Tukey taper), with
`Gxx` lightly smoothed (±4 bins) and band weight `W` = 1 inside `[fLow, fHigh]` with raised-cosine tapers one
octave outside. Dividing by the reference spectrum whitens the estimate, giving a sharp peak with pink noise or
programme. Sub-sample position by parabolic interpolation of |h|; a negative peak reports inverted polarity.

Confidence = `clamp((PNR−12)/18, 0, 1) · clamp(SR/6, 0, 1)`, where PNR is the peak relative to the RMS of the
estimate outside ±max(2 ms, 1/fLow) of the peak, and SR is the peak relative to the strongest competing peak
(both dB). Strong early reflections (SR < 6 dB) are reported as ambiguous. *Tracking* repeats the estimate; it is
*stable* when the last N confident (≥ 0.5) estimates agree within a tolerance, and can stop automatically.

An estimate is **valid** only with confidence ≥ 0.25 and a peak inside the search range. A peak on the edge of the
range (`atSearchLimit`) usually means the true delay is longer than the range. Band and range are set per engine;
the TF page has presets:
- Full range: 100 Hz–10 kHz, ±1 s.
- Subwoofer: 20–150 Hz.
- Long throw: 500 Hz–4 kHz, ±2 s.

For a band-limited subwoofer the found delay is the impulse peak, which includes the crossover's group delay
(LR4 at 90 Hz: about 5 ms). Align crossovers by phase, not by peak.

## Alignment of two sources (`align.hpp`)

**Common time base.** A captured trace stores its response after the delay compensation in use (`delayMs`). To
compare or sum two traces, each is put back on the absolute time base of the reference signal (`responseOnGrid`):
1. Interpolate on the target grid in log frequency: magnitude in dB; phase between neighbours by the shortest way
   round.
2. Apply `e^(−j2πf(captureDelay + offsetDelay))`, the offset gain and the polarity analytically.

The TF page draws traces relative to the first visible trace's compensation, so their phases are comparable by eye.

**Find alignment** (`findAlignment`) maximises the summed energy of A and the delayed B over the chosen band:
- **Weights:** per point, `w = log2` of its band width, so linear (FFT-bin) and logarithmic grids weigh every
  octave equally.
- **Objective:** `E(τ, p) = Σ w (|A|² + |B|²) + 2p·S(τ)`, with `S(τ) = Σ w Re(A*·B·e^(−j2πfτ))` and polarity
  `p = ±1`.
- **Search:** τ is scanned over ±range in 0.01 ms steps for both polarities, then refined to 0.001 ms.
- **Reported:**
  - the delay and polarity;
  - the efficiency `E / Σ w (|A|+|B|)²`, where 100 % is a perfect in-phase sum;
  - the gain over the louder source alone;
  - the energy-weighted remaining phase difference;
  - the best solution at least half a period of the band centre away. A crossover often has a second, almost as
    good, solution one period later; the next-best figure shows how distinct the choice is.

**Predicted sum and difference** are complex: `A + B`, and `A / B`, which gives the level and phase difference.
The difference has no capture time base, because the delays cancel in the ratio, so it is never moved onto the
common time base. Its level says nothing about where it is valid: it peaks where B has no output. Its phase is
therefore drawn where its coherence (below) is at least 30 %, that is, where both sources have signal.
Their coherence is derived from the inputs' noise-to-signal power ratios `n = (1 − γ²)/γ²` (`combinedCoherence`):
- **Sum:** `γ² = |A+B|² / (|A+B|² + n_A|A|² + n_B|B|²)`. The noises of separately captured sources are independent
  and add in power, so a source far below the other hardly matters. Taking the weaker input's coherence would
  condemn the sum wherever either source is out of band. A sum that cancels has coherence near 0.
- **Ratio:** `γ² = 1 / (1 + n_A + n_B)`; the relative errors add.

**Unwrapped phase display** (`unwrapForDisplay`):
- **What is unwrapped:** only points where the source has signal (within 40 dB of the curve's peak and coherence
  ≥ 30 %). Elsewhere the phase is noise, and unwrapping through it adds random whole turns to everything beyond.
  Example: a subwoofer above its passband.
- **Anchoring:** the first visible trace is shifted so that its shown point nearest 1 kHz lies in (−180°, 180°].
  Without a trace, the first live curve is anchored this way.
- **Matching:** every other curve is shifted by the whole number of turns that best matches the anchored curve
  (octave-weighted mean difference) where both are shown. Sources in phase at the crossover therefore overlap
  there, and a source a period late still shows by its different slope.
- **Verified on simulated captures:** unwrapping every point and anchoring at 1 kHz placed the sub a whole number of
  turns away from the main in 5 of 5 cases. This method keeps them within 1° through the crossover (test R2-D3).

## Impulse-response analysis (ISO 3382-1/-2 as reference)

- **Onset**: first sample at −20 dB re the peak of `h²`.
- **Band filtering**: Butterworth band-pass from a 3rd-order prototype (6th order). Decay parameters use
  time-reversed filtering (filter ringing does not lengthen short decays); energy ratios and STI use zero-phase
  (forward-backward) filtering, so the direct sound stays at its arrival time.
- **Lundeby** (noise floor and truncation): 10 ms envelope, noise from the last 10 %, regression from the peak to
  noise + 10 dB, crosspoint; then up to 10 iterations with 5 intervals per 10 dB of decay, noise re-estimated from
  10 dB below the crosspoint, regression from −5 dB to noise + 10 dB (+5 dB when the range is short). The energy
  of the modelled exponential tail beyond the crosspoint is added back (compensation).
- **Schroeder**: `EDC(t) = Σ_{τ≥t}^{t_c} h²(τ) + C`, in dB re its start.
- **EDT** (0…−10 dB), **T20** (−5…−25), **T30** (−5…−35): least squares on the EDC, `T = −60 / slope`. A fit is
  invalid when the EDC does not reach the lower limit before truncation.
  - **ISO 3382 dynamic range:** the bottom of the evaluation range must lie at least 10 dB above the noise, so INR
    ≥ 20 dB for EDT, 35 dB for T20 and 45 dB for T30.
  - **Flagging:** values that do not meet this are still reported (Lundeby compensation often keeps them close), but
    flagged (`*RangeOk`; `*` in the UI, `!` in the CLI, `*_range_ok` columns in CSV).
  - **RT60** comes from the T30 that meets the rule, else the T20 that does, else the best valid fit (flagged).
  - **Also reported:** curvature `100·(T30/T20 − 1)` % and the regression `|r|`.
- **C35/C50/C80/Cte, D50, Ts** from the zero-phase band energy with the noise floor subtracted and the tail
  compensation added to the late part.
- **ETC**: squared Hilbert envelope (analytic signal via FFT).
- **Reflections**: local maxima of the ETC (±0.5 ms) after the direct sound above a threshold (default −30 dB re
  direct); level re direct, time after direct, path difference `c·Δt`.
  - **Prominence:** a peak must also stand `reflectionProminenceDb` (default 12 dB) above the median ETC within ±5 ms,
    on both sides; the larger of the two medians counts.
  - **Why:** the envelope of a diffuse field almost never meets this, so its random peaks no longer fill the list
    (field audit AUD-19: 20 entries, 17 of them false, became exactly the 3 real reflections).
  - **0 dB** lists every local maximum.
- **Propagation delay / distance**: peak time re the IR time origin × speed of sound (default 343.2 m/s, set from
  temperature on the Settings page). Single-channel methods include the playback/recording latency.
- **Frequency-dependent window (FDW)**: at each frequency the IR is windowed to `cycles/f` seconds after the
  arrival (0.5 ms raised-cosine lead-in, half-Hann fade over the second half) and evaluated with a single-bin DFT.
  This is AETHER's interpretation of an "L-IFFT-style" frequency/time analysis.
- Verified on synthetic exponential decays: EDT/T20/T30 within 3–5 %, C50/C80 within 0.4 dB, D50 within 0.03,
  Ts within 5 %, truncation with a −50 dB noise floor within 25 % [ir].

## Speech intelligibility (IEC 60268-16 Ed. 4/5 as reference)

Indirect method from the octave-band IRs (125 Hz – 8 kHz, zero-phase filtered, truncated at the Lundeby point, noise
floor subtracted): `m(F) = |Σ e(t)·e^(−j2πFt)| / Σ e(t)` at the 14 modulation frequencies 0.63…12.5 Hz.

Optional corrections when absolute levels are known (speech spectrum from the A-weighted speech level with the
standard's male spectrum, noise octave levels measured or entered):
`m' = m · I_s / (I_s + I_n + I_am + I_rt)` with auditory masking `I_am = I_{k−1}·10^(amf/10)` from the total level of
the band below (amf = 0.5L−65 for L<63; 1.8L−146.9 for 63≤L<67; 0.5L−59.8 for 67≤L<100; −10 above) and the
absolute reception threshold (46, 27, 12, 6.5, 7.5, 8, 12 dB SPL).

`SNR_eff = 10·log10(m/(1−m))` clipped to ±15 dB, `TI = (SNR_eff+15)/30`, MTI = mean TI per band,
`STI = Σ α_k MTI_k − Σ β_k sqrt(MTI_k·MTI_{k+1})` with male weights α = (0.085, 0.127, 0.230, 0.233, 0.309,
0.224, 0.173), β = (0.085, 0.078, 0.065, 0.011, 0.047, 0.095). STIPA uses two modulation frequencies per band.
`CIS = 1 + log10(STI)`; ALcons from the Farrel Becker relation `170.5405·e^(−5.419·STI)` %. Verified against the
analytic MTF of exponential decays to ±0.02 STI [sti].

Limitation: the direct (signal-based) STIPA method with the modulated test signal is not implemented.

## Sound level meter (IEC 61672-1 as reference)

Per sample: A, C (biquad cascades) and Z; exponential time weighting `y += (x² − y)·(1−e^(−1/(τ·fs)))`, F: τ = 125 ms,
S: τ = 1 s (decay rates 34.7 and 4.34 dB/s are tested).
- **Peaks** are inter-sample ("true") peaks of the weighted signals (`TruePeakDetector`).
- **Method:** 4× oversampling with a 64-tap Kaiser-windowed sinc, each phase normalised to unity DC gain.
- **Accuracy:** the worst case over all sampling phases for a full-scale sine is −0.02 dB at 4 kHz, −0.17 dB at
  12 kHz and −0.30 dB at 16 kHz (48 kHz), with no over-reading. Sample peaks read up to 3 dB low at 12 kHz.
- **Gaps:** when no audio arrives for 1 s, the engine closes the running log interval as *partial*, then emits *gap
  start* and *gap end* records with the gap length. Readings carry `stale`, `inputConnected` and the data age.
Leq over a sliding window of 1 s … 24 h (per-second energy ring) and cumulative since reset; L10/L50/L90 from a
0.1 dB histogram of LAF sampled every 100 ms; C−A = LCeq − LAeq; octave-band Leq 31.5 Hz – 16 kHz with the
band-pass filters above.

Noise dose (per completed second): OSHA — criterion 90 dBA, 5 dB exchange, slow A level, threshold 80 dB:
`D += t / (8 h / 2^((L−90)/5))`, `TWA = 16.61·log10(D/100) + 90`. NIOSH — 85 dBA, 3 dB exchange, LAeq,1s,
threshold 80 dB, `TWA = 10·log10(D/100) + 85`. Projected 8-h dose after one minute of data.

## Signal generator

- Tones: double-precision phase accumulators; level = RMS of the tone in dBFS (peak = 10^(L/20)).
- Random noise (white, pink, red, custom slope −6…+6 dB/octave): Gaussian (xoshiro256** + Box-Muller) shaped by a
  parallel bank of one-pole sections (poles one octave apart from 10 Hz, half an octave in the top octaves, two
  Nyquist-shaping poles) whose residues are fitted by weighted least squares to the target magnitude at the actual
  sample rate; ±0.35 dB from 40 Hz to 16 kHz (tested at −1.5, −3, −6, +2 dB/oct). RMS normalised analytically from
  the chain's impulse-response energy.
- Pseudo-random noise: one period of 2^k samples built in the frequency domain (exact magnitude, random phases),
  exactly periodic — leakage-free with rectangular windows of the same length.
- Band-limited pink ("SMPTE-style"): periodic pink noise limited to 22.4 Hz – 22.4 kHz. It follows the band limits
  used for cinema alignment but is **not** the normative SMPTE ST 2095-1 sequence.
- Speech-weighted noise: periodic noise with the IEC 60268-16 male long-term speech spectrum (octave levels
  2.9, 2.9, −0.8, −6.8, −12.8, −18.8, −24.8 dB re LA).
- Sweeps: linear or exponential (Farina), automatic raised-cosine fades, optional silence gap, one-shot or loop.
- File playback: WAV/AIFF playlists, resampled offline (Kaiser-windowed sinc, 32 zero crossings) when the file rate
  differs from the session rate.

## Excitation and deconvolution

Linear deconvolution `h = IFFT(Y·X*/(|X|² + ε(f)))` with ε = −80 dB re max |X|² inside the excitation band and 0 dB
outside (half-octave transitions). Band-limiting is zero-phase, so low-frequency ringing extends before each
arrival; a pre-roll keeps it (the IR's t = 0 is then at the pre-roll index). Periodic deconvolution averages whole
periods synchronously after discarding settling periods.
