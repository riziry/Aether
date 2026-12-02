// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/biquad.hpp"

#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace aether::dsp {

// Frequency weightings defined in IEC 61672-1 (pole frequencies f1..f4 from the standard's Annex E).
enum class Weighting { Z, A, C };

[[nodiscard]] std::string_view weightingName(Weighting w);
[[nodiscard]] std::optional<Weighting> weightingFromName(std::string_view name);

// Exact analytic weighting in dB, normalised to 0 dB at 1 kHz.
[[nodiscard]] double weightingDb(Weighting w, double frequencyHz);

// Time-domain realisation for sound level metering: bilinear transform with per-pole pre-warping,
// normalised to 0 dB at 1 kHz. Accuracy versus the analytic curve is verified in the unit tests
// (within IEC 61672-1 class 1 acceptance limits up to 16 kHz at fs >= 44.1 kHz).
[[nodiscard]] BiquadCascade makeWeightingFilter(Weighting w, double fs);

// User-defined weighting / target curve: (frequency, dB) points, interpolated linearly in dB versus
// log-frequency and held flat outside the defined range.
class Curve {
public:
    Curve() = default;
    explicit Curve(std::vector<std::pair<double, double>> points);
    void setPoints(std::vector<std::pair<double, double>> points);
    [[nodiscard]] const std::vector<std::pair<double, double>>& points() const noexcept { return pts_; }
    [[nodiscard]] bool empty() const noexcept { return pts_.empty(); }
    [[nodiscard]] double at(double frequencyHz) const;

private:
    std::vector<std::pair<double, double>> pts_;
};

}  // namespace aether::dsp
