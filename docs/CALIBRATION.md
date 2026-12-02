# Calibration

AETHER relates digital levels to sound pressure with one number per input channel:

```
dB SPL = dBFS + offset
```

dBFS follows AES17 (a full-scale sine is 0 dBFS RMS). Calibrations are stored per channel *key*
(`<device id>#<channel>`), so they follow the channel across sessions, and every calibration and verification is
recorded with its date, method, microphone, serial number and notes in the data library.

## Methods

1. **Acoustic calibrator (preferred).** Fit the calibrator, let it stabilise, *Measure* (3 s RMS). AETHER also
   reports the dominant frequency and THD+N so a calibrator that is off or badly seated is noticed. The offset is
   `reference level − measured dBFS`.
2. **Microphone sensitivity.** From the sensitivity (mV/Pa), the interface's full-scale input (dBu, RMS of a
   full-scale sine) and the gain: `offset = 94 − 20·log10(V(1 Pa) / V(full scale))`. Only as accurate as the
   datasheet values and the gain setting.
3. **Manual offset.**

## Verification

*Verify now* measures the calibrator again and compares the calibrated reading with the reference (pass/fail
against a tolerance, default ±0.5 dB). The result is logged in the calibration history.

## Persistence and provenance

- **Storage:** calibrations are stored by channel key in sessions and in the workspace copy.
- **On start:** a normal start restores the last workspace, and with it the calibrations. The event log says so and
  asks for verification.
- **On the meter:** every calibrated SPL meter shows the method (calibrator, sensitivity, manual) and the local date
  and time of its calibration.
- **Verify before measuring:** a restored offset is only right if the microphone, the preamp gain and the interface
  are the same as when it was made. Check it with *Verify now* at the start of every job.

## What calibration does not do

- Without a valid calibration the RTA, SPL meters, logs and remote viewer show **dBFS** and say so; no dose is
  calculated.
- Changing the interface gain after calibrating invalidates the offset. AETHER records the gain noted at
  calibration time but cannot read most interfaces' gain.
- Software calibration is not certification. IEC 61672 class 1 / class 2 conformance needs a certified microphone
  and measurement chain, periodic laboratory verification and documented pattern evaluation. AETHER never claims
  class 1 or class 2 conformance.
- The location compensation offset (SPL page) estimates the level at another position by adding a fixed
  difference. It is applied only to calibrated channels, shown on every meter that uses it, and stored in logs and
  reports.
