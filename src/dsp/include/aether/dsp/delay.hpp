// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/types.hpp"

#include <span>
#include <vector>

namespace aether::dsp {

struct DelayFinderConfig {
    double fLow = 100.0;           // band used for the estimate (raised-cosine tapers one octave outside)
    double fHigh = 10000.0;
    double maxDelaySeconds = 1.0;  // search range (+/-)
};

struct DelayEstimate {
    bool valid = false;
    double delaySamples = 0.0;  // > 0: the measurement lags the reference
    double delaySeconds = 0.0;
    double confidence = 0.0;      // 0..1 heuristic, see docs/DSP.md
    double peakToNoiseDb = 0.0;   // main peak relative to the RMS of the estimate outside the peak region
    double secondaryRatioDb = 0.0;  // main peak relative to the strongest competing peak
    bool inverted = false;        // the main peak is negative (polarity inversion)
};

// Delay estimation by the impulse-response method: h = IFFT(W(f) * Gxy / Gxx) computed with zero padding
// (linear, not circular, correlation). Dividing by the reference auto-spectrum whitens the estimate, so
// pink noise and programme material give a sharp peak. Sub-sample position by parabolic interpolation.
[[nodiscard]] DelayEstimate findDelay(std::span<const float> reference, std::span<const float> measurement,
                                      double fs, const DelayFinderConfig& cfg = {});
[[nodiscard]] DelayEstimate findDelay(std::span<const double> reference, std::span<const double> measurement,
                                      double fs, const DelayFinderConfig& cfg = {});

}  // namespace aether::dsp
