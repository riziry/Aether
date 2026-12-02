// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/biquad.hpp"
#include "aether/dsp/fft.hpp"
#include "aether/dsp/random.hpp"
#include "aether/dsp/types.hpp"

#include <vector>

namespace aether::test {

inline std::vector<double> whiteNoise(std::size_t n, std::uint64_t seed, double rms = 0.1) {
    dsp::Random r(seed);
    std::vector<double> x(n);
    for (auto& v : x) v = r.gaussian() * rms;
    return x;
}

inline std::vector<float> toFloat(const std::vector<double>& x) { return {x.begin(), x.end()}; }

inline std::vector<double> sine(std::size_t n, double f, double fs, double amp, double phase = 0.0) {
    std::vector<double> x(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = amp * std::sin(dsp::kTwoPi * f * static_cast<double>(i) / fs + phase);
    return x;
}

inline double meanSquare(const std::vector<double>& x) {
    double s = 0.0;
    for (double v : x) s += v * v;
    return x.empty() ? 0.0 : s / static_cast<double>(x.size());
}

// Fractional delay by frequency-domain phase shift (circular; use with long zero-padded signals).
inline std::vector<double> fractionalDelay(const std::vector<double>& x, double delaySamples) {
    const std::size_t n = dsp::nextPowerOfTwo(x.size() * 2);
    std::vector<double> buf(n, 0.0);
    std::copy(x.begin(), x.end(), buf.begin());
    auto fft = dsp::makeRealFft(n);
    std::vector<dsp::Complex> X(n / 2 + 1);
    fft->forward(buf.data(), X.data());
    for (std::size_t k = 0; k < X.size(); ++k)
        X[k] *= std::polar(1.0, -dsp::kTwoPi * static_cast<double>(k) * delaySamples / static_cast<double>(n));
    X.back() = dsp::Complex(X.back().real(), 0.0);
    fft->inverse(X.data(), buf.data());
    buf.resize(x.size());
    return buf;
}

}  // namespace aether::test
