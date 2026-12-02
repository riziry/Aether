// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/truepeak.hpp"

#include "aether/dsp/types.hpp"

#include <algorithm>
#include <cmath>

namespace aether::dsp {

namespace {

using Table = std::array<std::array<double, TruePeakDetector::kTaps>, TruePeakDetector::kPhases>;

double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-17 * sum) break;
    }
    return sum;
}

// Phase p interpolates the signal at input time n - (kTaps/2 - 1) - p/L, i.e. at the four quarter-sample
// positions between two input samples in the middle of the history.
Table design() {
    constexpr int L = TruePeakDetector::kPhases, T = TruePeakDetector::kTaps;
    constexpr double beta = 7.0, cutoff = 0.92;  // cut-off relative to the input Nyquist frequency
    Table t{};
    for (int p = 0; p < L; ++p) {
        const double frac = static_cast<double>(p) / L;
        double sum = 0.0;
        for (int k = 0; k < T; ++k) {
            // tap k multiplies x[n - k]; evaluate at time n - (T/2 - 1) - frac
            const double x = static_cast<double>(T / 2 - 1 - k) + frac;  // distance from the evaluation point
            const double r = x / (T / 2.0);
            const double w = std::abs(r) >= 1.0 ? 0.0 : besselI0(beta * std::sqrt(1.0 - r * r)) / besselI0(beta);
            const double s = x == 0.0 ? 1.0 : std::sin(kPi * cutoff * x) / (kPi * cutoff * x);
            t[static_cast<std::size_t>(p)][static_cast<std::size_t>(k)] = cutoff * s * w;
            sum += t[static_cast<std::size_t>(p)][static_cast<std::size_t>(k)];
        }
        for (auto& v : t[static_cast<std::size_t>(p)]) v /= sum;  // unity DC gain per phase
    }
    return t;
}

const Table& table() {
    static const Table t = design();
    return t;
}

}  // namespace

TruePeakDetector::TruePeakDetector() noexcept { (void)table(); }

void TruePeakDetector::reset() noexcept {
    hist_.fill(0.0);
    head_ = 0;
    warm_ = 0;
}

double TruePeakDetector::process(double x) noexcept {
    head_ = (head_ + kTaps - 1) % kTaps;
    hist_[head_] = x;
    if (warm_ < kTaps) {
        ++warm_;
        return std::abs(x);
    }
    const Table& t = table();
    double peak = 0.0;
    for (std::size_t p = 0; p < kPhases; ++p) {
        double acc = 0.0;
        for (std::size_t k = 0; k < kTaps; ++k) acc += t[p][k] * hist_[(head_ + k) % kTaps];
        peak = std::max(peak, std::abs(acc));
    }
    return peak;
}

}  // namespace aether::dsp
