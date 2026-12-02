// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/types.hpp"

#include <span>
#include <vector>

namespace aether::dsp {

struct SweepSpec {
    double fStart = 20.0;
    double fEnd = 20000.0;
    double seconds = 5.0;
    bool logarithmic = true;      // exponential sweep (Farina); false = linear sweep
    double amplitude = 0.5;       // peak amplitude
    double fadeInSeconds = -1.0;  // < 0: automatic (about 1/6 octave, at most 5% of the sweep)
    double fadeOutSeconds = -1.0; // < 0: automatic (about 1/24 octave, at most 2% of the sweep)
};

// Exponential: x(t) = sin(2 pi f1 T / ln(f2/f1) * (exp(t ln(f2/f1) / T) - 1)).
// Linear:      x(t) = sin(2 pi (f1 t + (f2 - f1) t^2 / (2T))).
[[nodiscard]] std::vector<double> makeSweep(const SweepSpec& spec, double fs);

struct DeconvolutionOptions {
    double fLow = 20.0;              // excitation band; outside it the inverse is strongly regularised
    double fHigh = 20000.0;
    double inBandRegularizationDb = -80.0;   // relative to max |X|^2
    double outOfBandRegularizationDb = 0.0;  // relative to max |X|^2
    // Samples of negative time to keep before t = 0. Band-limiting is zero-phase, so low-frequency ringing
    // extends before each arrival; keep a pre-roll when arrivals occur shortly after t = 0.
    std::size_t preRollSamples = 0;
};

// Linear deconvolution h = IFFT(Y conj(X) / (|X|^2 + eps(f))), zero-padded to avoid circular wrap.
// Returns outLength samples starting at t = -preRollSamples (t = 0 is the first excitation sample). For
// exponential sweeps, harmonic distortion products appear at clearly negative times (keep the pre-roll
// shorter than the delay of the second harmonic to exclude them).
[[nodiscard]] std::vector<double> deconvolve(std::span<const double> recorded, std::span<const double> excitation,
                                             double fs, std::size_t outLength, const DeconvolutionOptions& opt = {});

// Periodic (circular) deconvolution for exactly periodic excitation. `recorded` holds consecutive periods;
// the first skipPeriods (settling) are discarded, the remaining whole periods are averaged synchronously,
// then h = IFFT(Y_avg / X) with regularisation where the excitation has no energy.
[[nodiscard]] std::vector<double> periodicDeconvolve(std::span<const double> recorded, std::span<const double> period,
                                                     std::size_t skipPeriods, std::size_t* periodsUsed = nullptr);

}  // namespace aether::dsp
