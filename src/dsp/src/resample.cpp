// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/resample.hpp"

#include "aether/dsp/types.hpp"
#include "aether/dsp/window.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace aether::dsp {

std::vector<float> resample(std::span<const float> in, double fsIn, double fsOut) {
    if (fsIn <= 0.0 || fsOut <= 0.0) throw std::invalid_argument("resample: invalid rates");
    if (in.empty()) return {};
    if (std::abs(fsIn - fsOut) < 1e-9) return std::vector<float>(in.begin(), in.end());

    constexpr int kZero = 32;    // zero crossings per side
    constexpr int kOver = 512;   // table points per zero crossing
    constexpr double kBeta = 9.0;
    std::vector<double> table(static_cast<std::size_t>(kZero * kOver + 2));
    const double i0b = besselI0(kBeta);
    for (std::size_t i = 0; i < table.size(); ++i) {
        const double u = static_cast<double>(i) / kOver;
        const double sinc = u == 0.0 ? 1.0 : std::sin(kPi * u) / (kPi * u);
        const double r = std::min(1.0, u / kZero);
        table[i] = sinc * besselI0(kBeta * std::sqrt(1.0 - r * r)) / i0b;
    }
    const double fc = 0.97 * std::min(1.0, fsOut / fsIn);  // cutoff relative to the input Nyquist
    const double ratio = fsIn / fsOut;
    const auto outLen = static_cast<std::size_t>(std::floor(static_cast<double>(in.size()) / ratio));
    const auto reach = static_cast<long long>(std::ceil(kZero / fc));
    std::vector<float> out(outLen);
    const auto n = static_cast<long long>(in.size());
    for (std::size_t j = 0; j < outLen; ++j) {
        const double t = static_cast<double>(j) * ratio;
        const auto c = static_cast<long long>(std::floor(t));
        double acc = 0.0;
        for (long long k = std::max(0LL, c - reach + 1); k <= std::min(n - 1, c + reach); ++k) {
            const double u = std::abs(t - static_cast<double>(k)) * fc * kOver;
            const auto i = static_cast<std::size_t>(u);
            if (i + 1 >= table.size()) continue;
            const double f = u - static_cast<double>(i);
            acc += static_cast<double>(in[static_cast<std::size_t>(k)]) * (table[i] + f * (table[i + 1] - table[i]));
        }
        out[j] = static_cast<float>(acc * fc);
    }
    return out;
}

}  // namespace aether::dsp
