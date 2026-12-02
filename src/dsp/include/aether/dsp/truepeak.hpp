// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>

namespace aether::dsp {

// Inter-sample ("true") peak detector: 4x oversampling with a 64-tap Kaiser-windowed sinc interpolator
// (16 taps per phase, each phase normalised to unity DC gain). The largest absolute value of the four
// interpolated points per input sample is returned. For a full-scale sine the worst-case reading error is
// about -0.2 dB at 12 kHz and -0.6 dB at 20 kHz (48 kHz sampling), against up to -3 dB (12 kHz) and
// -10 dB (20 kHz) for plain sample peaks. Latency: 8 input samples (irrelevant for peak hold).
class TruePeakDetector {
public:
    static constexpr int kPhases = 4;
    static constexpr int kTaps = 16;  // per phase

    TruePeakDetector() noexcept;
    void reset() noexcept;
    [[nodiscard]] double process(double x) noexcept;

private:
    std::array<double, kTaps> hist_{};  // newest sample at index head_
    std::size_t head_ = 0;
    std::size_t warm_ = 0;  // samples since reset: plain |x| until the history is full (no start-up overshoot)
};

}  // namespace aether::dsp
