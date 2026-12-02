// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/types.hpp"

#include <span>
#include <vector>

namespace aether::dsp {

// Fractional-octave smoothing on an arbitrary, strictly increasing frequency grid.
//
// Each output point i is the frequency-weighted mean of the input over [f_i * 2^(-1/(2b)), f_i * 2^(1/(2b))],
// treating the input as piecewise constant over cells bounded by the midpoints between neighbouring
// frequencies. The operation is linear, so it is applied to power quantities (auto-spectra) and, for
// transfer functions, separately to the real and imaginary parts of the cross-spectrum. Smoothing the
// spectra before forming H = Gxy/Gxx and coherence keeps both estimates mutually consistent.
//
// fraction = b (e.g. 3 for 1/3-octave). fraction <= 0 copies the input unchanged.
class FractionalOctaveSmoother {
public:
    void configure(std::span<const double> freqs, double fraction);
    [[nodiscard]] bool active() const noexcept { return fraction_ > 0.0; }
    [[nodiscard]] std::size_t size() const noexcept { return lo_.size(); }

    void apply(std::span<const double> in, std::span<double> out) const;
    void apply(std::span<const Complex> in, std::span<Complex> out) const;

private:
    template <class T>
    void run(std::span<const T> in, std::span<T> out) const;

    double fraction_ = 0.0;
    std::vector<double> cellLo_, cellHi_;   // cell edges of the input grid
    std::vector<double> lo_, hi_;           // smoothing interval per output point
    std::vector<std::size_t> first_, last_; // cell range touched by each interval
};

}  // namespace aether::dsp
