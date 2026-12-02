// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace aether::dsp {

enum class WindowType {
    Rectangular,
    Hann,
    Hamming,
    Blackman,
    BlackmanHarris,  // 4-term, -92 dB side lobes
    Nuttall,         // 4-term Blackman-Nuttall
    FlatTop,         // 5-term flat top (amplitude-accurate)
    Kaiser,          // parameter: beta (default 9)
    Tukey,           // parameter: taper fraction alpha (default 0.25)
    Bartlett,        // triangular
};

struct WindowProperties {
    double coherentGain = 1.0;  // mean(w)
    double powerGain = 1.0;     // mean(w^2)
    double enbwBins = 1.0;      // equivalent noise bandwidth in bins: N*sum(w^2)/sum(w)^2
    double sum = 0.0;           // sum(w)
    double sumSquares = 0.0;    // sum(w^2)
};

// Periodic ("DFT-even") windows are used for spectral analysis; symmetric windows for filter design.
[[nodiscard]] std::vector<double> makeWindow(WindowType type, std::size_t n, double param = -1.0, bool periodic = true);
[[nodiscard]] WindowProperties windowProperties(std::span<const double> w);

[[nodiscard]] std::string_view windowName(WindowType type);
[[nodiscard]] std::optional<WindowType> windowFromName(std::string_view name);
[[nodiscard]] std::span<const WindowType> allWindowTypes();

// Zeroth-order modified Bessel function of the first kind (used by Kaiser windows and resampler).
[[nodiscard]] double besselI0(double x);

}  // namespace aether::dsp
