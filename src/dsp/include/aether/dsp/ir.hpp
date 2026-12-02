// SPDX-License-Identifier: GPL-3.0-or-later
//
// Impulse-response analysis. Room-acoustic parameters follow the definitions of ISO 3382-1/-2 and
// speech intelligibility IEC 60268-16 as technical references. AETHER does not claim conformance
// or certification to those standards.
#pragma once

#include "aether/dsp/sti.hpp"
#include "aether/dsp/types.hpp"

#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <vector>

namespace aether::dsp {

inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

struct DecayFit {
    bool valid = false;
    double seconds = kNaN;          // -60 / slope
    double slopeDbPerSecond = 0.0;
    double interceptDb = 0.0;
    double correlation = 0.0;       // |r| of the linear regression
    double startDb = 0.0, endDb = 0.0;
};

struct LundebyResult {
    std::size_t truncation = 0;   // crosspoint (samples from the start of the energy sequence)
    double noisePower = 0.0;      // mean energy per sample of the noise floor
    double compensation = 0.0;    // modelled energy of the decay beyond the truncation point
    double slopeDbPerSecond = 0.0;
    double dynamicRangeDb = 0.0;  // smoothed peak level above the noise floor
    int iterations = 0;
    bool converged = false;
};

struct BandParameters {
    std::string label;            // "125", "1k", "A", "Z"
    double center = 0.0;          // 0 for broadband
    DecayFit edt, t20, t30;
    // ISO 3382 dynamic range: the bottom of the evaluation range must lie at least 10 dB above the noise,
    // i.e. INR >= 20 dB (EDT, 0..-10 dB), 35 dB (T20) and 45 dB (T30). Values outside this are still
    // reported (they can be useful) but flagged.
    bool edtRangeOk = false, t20RangeOk = false, t30RangeOk = false;
    double rt = kNaN;             // reported reverberation time: T30 meeting the range rule, else T20 meeting it,
                                  // else the best valid fit (then rtRangeOk = false)
    bool rtRangeOk = false;
    std::string rtSource;         // "T30" or "T20"
    double c35 = kNaN, c50 = kNaN, c80 = kNaN, cte = kNaN;  // clarity (dB); cte uses the custom split
    double d50 = kNaN;            // definition (0..1)
    double tsMs = kNaN;           // centre time
    double noiseFloorDb = kNaN;   // relative to the smoothed peak
    double inrDb = kNaN;          // impulse-to-noise ratio
    double truncationSeconds = kNaN;
    double curvaturePercent = kNaN;  // 100 * (T30/T20 - 1)
    bool lundebyConverged = false;
    std::vector<float> edcDb;     // Schroeder decay curve (decimated for display)
    double edcStepSeconds = 0.0;
};

struct Reflection {
    double timeMs = 0.0;          // after the direct sound
    double levelDb = 0.0;         // relative to the direct sound (ETC)
    double pathDifferenceM = 0.0;
};

struct IrAnalysisConfig {
    int bandFraction = 1;          // 1 = octave, 3 = 1/3 octave, 0 = broadband only
    double fMin = 63.0;            // band centre range
    double fMax = 8000.0;
    bool reverseFiltering = true;  // time-reversed band filtering for decay parameters
    double earlyLateSplitMs = 80.0;
    double speedOfSound = 343.2;   // m/s
    double reflectionThresholdDb = -30.0;
    double reflectionProminenceDb = 12.0;  // above the local (+-5 ms) median ETC; 0 = list every local maximum
    int maxReflections = 20;
    bool computeSti = true;
    StiConditions sti;
};

struct IrAnalysis {
    bool valid = false;
    double fs = 0.0;
    std::size_t length = 0;
    std::size_t onsetIndex = 0, peakIndex = 0;
    double onsetMs = 0.0, peakMs = 0.0;  // relative to the IR time origin (zeroIndex)
    double distanceM = 0.0;              // peakMs * speed of sound
    BandParameters broadbandZ, broadbandA;
    std::vector<BandParameters> bands;
    std::vector<Reflection> reflections;
    StiResult sti;
    std::vector<float> etcDb;            // energy-time curve, dB re peak (full length)
};

[[nodiscard]] IrAnalysis analyzeImpulseResponse(std::span<const double> ir, double fs, const IrAnalysisConfig& cfg = {},
                                                std::size_t zeroIndex = 0);

// Building blocks, public for testing and reuse.
[[nodiscard]] std::size_t findOnset(std::span<const double> ir, double thresholdDb = -20.0);
[[nodiscard]] LundebyResult lundeby(std::span<const double> energy, double fs);
[[nodiscard]] std::vector<double> schroederDb(std::span<const double> energy, std::size_t truncation, double compensation);
[[nodiscard]] DecayFit fitDecay(std::span<const double> edcDb, double fs, double startDb, double endDb);
// Squared Hilbert envelope (energy-time curve), linear.
[[nodiscard]] std::vector<double> energyTimeCurve(std::span<const double> ir);

struct FrequencyResponse {
    std::vector<double> freq, magnitudeDb, phaseDeg;
};
// Plain FFT frequency response of the whole IR (zero padded to a power of two).
[[nodiscard]] FrequencyResponse irFrequencyResponse(std::span<const double> ir, double fs, std::size_t zeroIndex = 0);
// Frequency-dependent windowing: at each frequency f the IR is windowed to `cycles` periods (cycles / f seconds)
// after the arrival, with a short raised-cosine lead-in, then evaluated by a single-bin DFT. Removes late
// reflections progressively at high frequencies (loudspeaker / direct-field analysis).
[[nodiscard]] FrequencyResponse frequencyDependentWindow(std::span<const double> ir, double fs, std::size_t peakIndex,
                                                         double cycles, double fMin, double fMax, int pointsPerOctave);

struct Spectrogram {
    std::vector<double> times;   // frame centre times (s, relative to sample 0)
    std::vector<double> freqs;   // bin frequencies
    std::vector<float> db;       // row-major [time][bin], Parseval-normalised power in dBFS
    std::size_t bins = 0;
};
[[nodiscard]] Spectrogram computeSpectrogram(std::span<const double> x, double fs, std::size_t fftSize, std::size_t hop);

}  // namespace aether::dsp
