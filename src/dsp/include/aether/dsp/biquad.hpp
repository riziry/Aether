// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/types.hpp"

#include <array>
#include <vector>

namespace aether::dsp {

// H(z) = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2)
struct BiquadCoeffs {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    [[nodiscard]] Complex response(double f, double fs) const;
};

// Cascade of biquads in transposed direct form II (double precision state).
class BiquadCascade {
public:
    BiquadCascade() = default;
    explicit BiquadCascade(std::vector<BiquadCoeffs> sections, double gain = 1.0);

    void setSections(std::vector<BiquadCoeffs> sections, double gain = 1.0);
    void reset() noexcept;
    [[nodiscard]] bool empty() const noexcept { return c_.empty(); }

    double process(double x) noexcept {
        double y = x * gain_;
        for (std::size_t i = 0; i < c_.size(); ++i) {
            const BiquadCoeffs& c = c_[i];
            auto& s = s_[i];
            const double out = c.b0 * y + s[0];
            s[0] = c.b1 * y - c.a1 * out + s[1];
            s[1] = c.b2 * y - c.a2 * out;
            y = out;
        }
        return y;
    }
    void process(const float* in, float* out, std::size_t n) noexcept;
    void process(const double* in, double* out, std::size_t n) noexcept;

    [[nodiscard]] Complex response(double f, double fs) const;
    [[nodiscard]] const std::vector<BiquadCoeffs>& sections() const noexcept { return c_; }
    [[nodiscard]] double gain() const noexcept { return gain_; }

private:
    std::vector<BiquadCoeffs> c_;
    std::vector<std::array<double, 2>> s_;
    double gain_ = 1.0;
};

// Butterworth designs using the bilinear transform with frequency pre-warping.
[[nodiscard]] BiquadCascade butterworthLowpass(int order, double fc, double fs);
[[nodiscard]] BiquadCascade butterworthHighpass(int order, double fc, double fs);
// Band-pass from an analog low-pass prototype of the given order (resulting filter order = 2*order),
// normalised to unity gain at the geometric centre frequency.
[[nodiscard]] BiquadCascade butterworthBandpass(int prototypeOrder, double f1, double f2, double fs);

// Zero-phase filtering (forward, then backward), used for offline analysis.
void filtfilt(BiquadCascade& filter, std::vector<double>& x);

}  // namespace aether::dsp
