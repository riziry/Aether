// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sound level meter calculations (IEC 61672-1 time and frequency weightings as reference).
// Levels are 10*log10(mean square) + 3.01 dB (AES17 dBFS) + calibration offset, so with a valid
// calibration offset they read dB SPL. Software calibration does not make a measurement system
// conform to IEC 61672 class 1/2; see docs/CALIBRATION.md.
#pragma once

#include "aether/dsp/biquad.hpp"
#include "aether/dsp/truepeak.hpp"

#include <cstddef>
#include <vector>

namespace aether::dsp {

struct SplConfig {
    double sampleRate = 48000.0;
    double calibrationOffsetDb = 0.0;  // dB SPL = dBFS + offset
    int leqWindowSeconds = 60;         // sliding Leq integration period, 1 s .. 24 h
    bool octaveBands = true;           // octave-band Leq 31.5 Hz .. 16 kHz
    double lnIntervalSeconds = 0.1;    // LAF sampling period for L10/L50/L90
    double oshaThresholdDb = 80.0;     // levels below are excluded from the dose
    double nioshThresholdDb = 80.0;
};

struct SplLevels {
    double laf = 0, las = 0, lcf = 0, lcs = 0, lzf = 0, lzs = 0;  // current time-weighted levels
    double lapk = 0, lcpk = 0, lzpk = 0;                          // peak over the last 1..2 s
    double lafMax = 0, lafMin = 0, lasMax = 0, lasMin = 0;        // since reset
    double lapkMax = 0, lcpkMax = 0, lzpkMax = 0;
    double laeq = 0, lceq = 0, lzeq = 0;                          // sliding window
    double laeqTotal = 0, lceqTotal = 0, lzeqTotal = 0;           // since reset
    double l10 = 0, l50 = 0, l90 = 0;                             // from LAF, since reset
    double cMinusA = 0;                                           // LCeq - LAeq (sliding window)
    double oshaDosePercent = 0, oshaTwa = 0, oshaProjectedPercent = 0;
    double nioshDosePercent = 0, nioshTwa = 0, nioshProjectedPercent = 0;
    std::vector<double> octaveCenters, octaveLeq;                 // sliding window (Z-weighted bands)
    double elapsedSeconds = 0;
    double windowSeconds = 0;  // seconds actually covered by the sliding window so far
};

// Statistics accumulated since the previous takeInterval() call (used for logging).
struct SplInterval {
    double seconds = 0;
    double laeq = 0, lceq = 0, lzeq = 0;
    double lafMax = 0, lasMax = 0, lafMin = 0;
    double lapk = 0, lcpk = 0, lzpk = 0;
    std::vector<double> octaveLeq;
};

class SplMeter {
public:
    void configure(const SplConfig& cfg);
    void reset();
    void process(const float* x, std::size_t n);
    void process(const double* x, std::size_t n);

    [[nodiscard]] SplLevels levels() const;
    SplInterval takeInterval();
    [[nodiscard]] const SplConfig& config() const noexcept { return cfg_; }
    [[nodiscard]] double levelFromMeanSquare(double ms) const;
    [[nodiscard]] double levelFromPeak(double peak) const;

    // OSHA (90 dBA criterion, 5 dB exchange) and NIOSH (85 dBA, 3 dB) dose increment for `seconds` at level L.
    [[nodiscard]] static double oshaDoseIncrement(double levelDb, double seconds, double threshold = 80.0);
    [[nodiscard]] static double nioshDoseIncrement(double levelDb, double seconds, double threshold = 80.0);
    [[nodiscard]] static double oshaTwa(double dosePercent);
    [[nodiscard]] static double nioshTwa(double dosePercent);

private:
    template <class T>
    void prime(const T* x, std::size_t n);
    void sample(double x);
    void endOfSecond();
    double percentile(double exceeded) const;

    SplConfig cfg_;
    BiquadCascade fa_, fc_;
    std::vector<BiquadCascade> oct_;
    std::vector<double> octCenters_;
    double alphaF_ = 0, alphaS_ = 0;
    bool primed_ = false;
    double af_ = 0, as_ = 0, cf_ = 0, cs_ = 0, zf_ = 0, zs_ = 0;  // time-weighted mean squares

    // current second
    std::size_t samplesPerSecond_ = 48000, secCount_ = 0;
    double secA_ = 0, secC_ = 0, secZ_ = 0;
    std::vector<double> secOct_;
    double pkA_ = 0, pkC_ = 0, pkZ_ = 0, prevPkA_ = 0, prevPkC_ = 0, prevPkZ_ = 0;
    TruePeakDetector tpA_, tpC_, tpZ_;  // peaks are inter-sample (true) peaks

    // sliding window ring of per-second energies: [A, C, Z, oct...]
    std::size_t stride_ = 3, ringSeconds_ = 60, ringHead_ = 0, ringFilled_ = 0;
    std::vector<double> ring_, winSum_;

    // totals since reset
    double totA_ = 0, totC_ = 0, totZ_ = 0;
    std::size_t totSamples_ = 0;
    double lafMax_ = 0, lafMin_ = 1e300, lasMax_ = 0, lasMin_ = 1e300;
    double pkMaxA_ = 0, pkMaxC_ = 0, pkMaxZ_ = 0;
    double oshaDose_ = 0, nioshDose_ = 0;

    // Ln histogram of LAF (0.1 dB bins)
    static constexpr double kHistMinDb = -50.0;
    static constexpr std::size_t kHistBins = 2600;
    std::vector<std::size_t> hist_;
    std::size_t histCount_ = 0, lnInterval_ = 4800, lnCounter_ = 0;

    // interval (logging) accumulators
    double ivA_ = 0, ivC_ = 0, ivZ_ = 0;
    std::vector<double> ivOct_;
    long long ivSamples_ = 0;  // may be negative right after takeInterval() (see there)
    double ivLafMax_ = 0, ivLasMax_ = 0, ivLafMin_ = 1e300, ivPkA_ = 0, ivPkC_ = 0, ivPkZ_ = 0;
};

}  // namespace aether::dsp
