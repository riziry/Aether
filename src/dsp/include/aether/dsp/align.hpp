// SPDX-License-Identifier: GPL-3.0-or-later
//
// Alignment of two measured sources (main/sub, main/fill, main/delay): complex responses on a common time base,
// predicted summation and the delay/polarity that makes them add best over a chosen band.
#pragma once

#include "aether/dsp/types.hpp"

#include <span>
#include <string>
#include <vector>

namespace aether::dsp {

// A measured transfer function as stored in a trace: magnitude/phase after the capture's delay compensation,
// plus that compensation, plus alignment offsets to apply.
struct SourceResponse {
    std::span<const double> freq;
    std::span<const float> magnitudeDb;
    std::span<const float> phaseDeg;
    double captureDelayMs = 0.0;  // delay compensation in effect when the trace was captured
    double offsetDelayMs = 0.0;   // extra delay applied to this source (positive = later)
    double offsetGainDb = 0.0;
    bool invert = false;
};

// Complex response at `grid` frequencies on the absolute time base of the reference signal: the compensated
// response is interpolated (log frequency; magnitude in dB, phase by unwrapping between neighbours), then
// capture delay and offsets are applied analytically. Points outside the measured range are 0.
[[nodiscard]] std::vector<Complex> responseOnGrid(const SourceResponse& s, std::span<const double> grid);

struct AlignmentResult {
    bool valid = false;
    std::string message;          // why not valid
    double delayMs = 0.0;         // delay to add to B (negative: B must come earlier, i.e. delay A by -delayMs)
    bool invert = false;          // invert B's polarity
    double efficiencyPercent = 0; // band energy of |A+B|^2 relative to the ideal in-phase sum (|A|+|B|)^2
    double gainOverLouderDb = 0;  // band energy of the sum relative to the louder source alone
    double alternativeDelayMs = 0.0;  // best solution at least half a period away (crossover ambiguity)
    bool alternativeInvert = false;
    double alternativeEfficiencyPercent = 0;
    double phaseDifferenceDeg = 0;    // after alignment, energy-weighted mean of arg(A conj(B)) in the band
};

// Finds the delay (step 0.01 ms, refined to 0.001 ms) and polarity for B that maximise the summed energy over
// [fLo, fHi], weighted per octave. a and b are responseOnGrid() results on the same grid.
[[nodiscard]] AlignmentResult findAlignment(std::span<const double> grid, std::span<const Complex> a, std::span<const Complex> b,
                                            double fLo, double fHi, double maxDelayMs = 20.0, bool allowInvert = true);

// Coherence of a predicted sum (A + B) or ratio (A / B) from the inputs' coherences, through their
// noise-to-signal power ratios (1 - g) / g: the noises of a sum add, so a source far below the other hardly
// matters there (taking the weaker coherence would condemn a sum wherever either source is out of band); the
// relative errors of a ratio add. A sum that cancels has coherence near 0.
[[nodiscard]] double combinedCoherence(Complex a, Complex b, double coherenceA, double coherenceB, bool ratio);

// An unwrapped phase curve as drawn (degrees; NaN where not shown).
struct PhaseCurve {
    std::vector<double> freq;
    std::vector<double> deg;
};

// Phase prepared for an unwrapped plot. Only points marked valid take part: where a source has no energy its
// phase is noise, and unwrapping through noise adds random whole turns to everything beyond it (a subwoofer's
// response above its passband, a main's below). Valid points are unwrapped in order, across runs of invalid
// points as if they were neighbours; invalid points come out NaN. The curve is then moved by whole turns: to
// match `reference` best (octave-weighted mean difference) over the frequencies where both are shown, so that
// sources that are in phase overlap where they meet; or, with fewer than 3 common points, so that the valid
// point nearest `anchorHz` (log distance) lies in (-180, 180].
[[nodiscard]] std::vector<double> unwrapForDisplay(std::span<const double> freq, std::span<const double> wrappedDeg,
                                                   const std::vector<bool>& valid, double anchorHz = 1000.0,
                                                   const PhaseCurve* reference = nullptr);

}  // namespace aether::dsp
