// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/octave.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

namespace aether::dsp {

double octaveRatio() { return std::pow(10.0, 0.3); }

namespace {
double midband(int x, int b) {
    const double g = octaveRatio();
    if (b % 2 == 1) return 1000.0 * std::pow(g, static_cast<double>(x) / b);
    return 1000.0 * std::pow(g, (2.0 * x + 1.0) / (2.0 * b));
}
}  // namespace

double nominalFrequency(double exact, int fraction) {
    if (exact <= 0.0) return exact;
    if (fraction == 1 || fraction == 3) {
        // R10 preferred numbers.
        static constexpr double kR10[] = {1.0, 1.25, 1.6, 2.0, 2.5, 3.15, 4.0, 5.0, 6.3, 8.0, 10.0};
        const double decade = std::pow(10.0, std::floor(std::log10(exact)));
        const double m = exact / decade;
        double best = kR10[0];
        for (double c : kR10)
            if (std::abs(std::log(c / m)) < std::abs(std::log(best / m))) best = c;
        return best * decade;
    }
    // Finer resolutions: three significant figures.
    const double mag = std::pow(10.0, std::floor(std::log10(exact)) - 2.0);
    return std::round(exact / mag) * mag;
}

std::vector<Band> makeFractionalOctaveBands(int b, double fMin, double fMax) {
    if (b < 1 || b > 96) throw std::invalid_argument("band fraction must be 1..96");
    if (fMin <= 0.0 || fMax <= fMin) throw std::invalid_argument("invalid band frequency range");
    const double g = octaveRatio();
    const double halfBand = std::pow(g, 1.0 / (2.0 * b));
    // Solve for x range: f_m = 1000 * G^(x/b) (approx for even b).
    const int xLo = static_cast<int>(std::floor(b * std::log(fMin / 1000.0) / std::log(g))) - 2;
    const int xHi = static_cast<int>(std::ceil(b * std::log(fMax / 1000.0) / std::log(g))) + 2;
    std::vector<Band> bands;
    for (int x = xLo; x <= xHi; ++x) {
        const double fm = midband(x, b);
        // Ranges are given in nominal frequencies ("20 Hz .. 20 kHz"); the exact 20 Hz band is 19.95 Hz.
        const double nominal = nominalFrequency(fm, b);
        if (nominal < fMin * (1.0 - 1e-9) || nominal > fMax * (1.0 + 1e-9)) continue;
        Band band;
        band.index = x;
        band.center = fm;
        band.lower = fm / halfBand;
        band.upper = fm * halfBand;
        band.nominal = nominal;
        bands.push_back(band);
    }
    return bands;
}

std::string frequencyLabel(double hz) {
    auto trim = [](std::string s) {
        if (s.find('.') != std::string::npos) {
            while (!s.empty() && s.back() == '0') s.pop_back();
            if (!s.empty() && s.back() == '.') s.pop_back();
        }
        return s;
    };
    if (hz >= 1000.0) return trim(std::format("{:.2f}", hz / 1000.0)) + "k";
    if (hz >= 100.0) return trim(std::format("{:.0f}", hz));
    if (hz >= 10.0) return trim(std::format("{:.1f}", hz));
    return trim(std::format("{:.2f}", hz));
}

void BandAggregator::configure(std::span<const Band> bands, std::span<const double> lo, std::span<const double> hi) {
    if (lo.size() != hi.size()) throw std::invalid_argument("cell edge arrays differ in size");
    offsets_.assign(1, 0);
    contrib_.clear();
    under_.clear();
    std::size_t start = 0;
    for (const Band& band : bands) {
        // Cells are sorted by frequency; skip cells entirely below the band.
        while (start < lo.size() && hi[start] <= band.lower) ++start;
        double covered = 0.0;
        double minCell = 1e300;
        for (std::size_t c = start; c < lo.size() && lo[c] < band.upper; ++c) {
            const double width = hi[c] - lo[c];
            if (width <= 0.0) continue;
            const double overlap = std::min(hi[c], band.upper) - std::max(lo[c], band.lower);
            if (overlap <= 0.0) continue;
            contrib_.push_back({static_cast<std::uint32_t>(c), overlap / width});
            covered += overlap;
            minCell = std::min(minCell, width);
        }
        offsets_.push_back(static_cast<std::uint32_t>(contrib_.size()));
        const double bw = band.upper - band.lower;
        under_.push_back(covered < 0.999 * bw || minCell * 2.0 > bw);
    }
}

void BandAggregator::configureUniform(std::span<const Band> bands, double df, std::size_t numBins) {
    std::vector<double> lo(numBins), hi(numBins);
    for (std::size_t k = 0; k < numBins; ++k) {
        lo[k] = std::max(0.0, (static_cast<double>(k) - 0.5) * df);
        hi[k] = (static_cast<double>(k) + 0.5) * df;
    }
    configure(bands, lo, hi);
}

void BandAggregator::apply(std::span<const double> cellPower, std::span<double> bandPower) const {
    const std::size_t nb = bandCount();
    for (std::size_t b = 0; b < nb && b < bandPower.size(); ++b) {
        double s = 0.0;
        for (std::uint32_t i = offsets_[b]; i < offsets_[b + 1]; ++i) {
            const auto& c = contrib_[i];
            if (c.cell < cellPower.size()) s += cellPower[c.cell] * c.weight;
        }
        bandPower[b] = s;
    }
}

}  // namespace aether::dsp
