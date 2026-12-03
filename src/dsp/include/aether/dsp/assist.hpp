// SPDX-License-Identifier: GPL-3.0-or-later
//
// Field assistants built on measured spectra and transfer functions:
// - ring-out: narrow spectral peaks that stand out from their surroundings (feedback building up);
// - EQ suggestion: parametric bands that bring a measured response towards a target.
// They propose; the engineer decides. Nothing here changes a signal.
#pragma once

#include <span>
#include <string>
#include <vector>

namespace aether::dsp {

// "A4 +12 c" style name of the nearest equal-tempered note (A4 = 440 Hz).
[[nodiscard]] std::string noteName(double frequencyHz);

struct RingCandidate {
    double frequencyHz = 0.0;  // interpolated between bins
    double levelDb = 0.0;      // level of the peak bin
    double prominenceDb = 0.0; // above the median level within +-1/3 octave
    std::string note;
};

// Narrow peaks of a narrowband spectrum (frequency, level per bin) that stand at least minProminenceDb above the
// median of their +-1/3-octave surroundings, strongest prominence first. Peaks closer than 1/12 octave count once.
[[nodiscard]] std::vector<RingCandidate> findRingingPeaks(std::span<const double> freq, std::span<const float> levelDb,
                                                          double minProminenceDb = 10.0, std::size_t maxCount = 8,
                                                          double fLo = 60.0, double fHi = 16000.0);

// Analog peaking (bell) filter response in dB, the form parametric EQs implement:
// H(s) = (s^2 + s (A/Q) w0 + w0^2) / (s^2 + s/(A Q) w0 + w0^2), A = 10^(gain/40).
[[nodiscard]] double peakingResponseDb(double f, double centreHz, double gainDb, double q);

struct EqBand {
    double frequencyHz = 1000.0;
    double gainDb = 0.0;
    double q = 1.0;
};

struct EqOptions {
    double fLo = 60.0, fHi = 16000.0;  // band the suggestion works on
    int maxBands = 8;
    double maxCutDb = 12.0;
    double maxBoostDb = 3.0;           // boosts are small and only for broad dips
    double minBoostWidthOct = 0.5;     // narrower dips are cancellations: EQ cannot fill them
    double minQ = 0.4, maxQ = 10.0;
    double stopDb = 1.0;               // stop when the largest remaining deviation is below this
};

struct EqSuggestion {
    std::vector<EqBand> bands;            // in the order found (largest problem first)
    double rmsBeforeDb = 0.0, rmsAfterDb = 0.0;  // deviation from the target over [fLo, fHi], per-octave weighted
    std::vector<double> correctionDb;     // summed response of the bands at each input frequency
    std::vector<double> skippedDipsHz;    // narrow dips left alone (likely acoustic cancellation)
};

// deviationDb = measured - target (both smoothed, e.g. 1/6 octave), on any increasing frequency grid.
[[nodiscard]] EqSuggestion suggestEq(std::span<const double> freq, std::span<const double> deviationDb, const EqOptions& options = {});

}  // namespace aether::dsp
