// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace aether::dsp {

// Fractional-octave band per IEC 61260-1:2014 (base-ten system, G = 10^(3/10)).
// Mid-band: f_m = 1000 * G^(x/b) for odd b, 1000 * G^((2x+1)/(2b)) for even b.
// Edges: f_m * G^(-1/(2b)) and f_m * G^(+1/(2b)).
struct Band {
    int index = 0;        // band number x
    double center = 0.0;  // exact mid-band frequency (Hz)
    double lower = 0.0;
    double upper = 0.0;
    double nominal = 0.0;  // preferred/nominal frequency used for labels
};

inline constexpr int kSupportedBandFractions[] = {1, 3, 6, 12, 24, 48};

[[nodiscard]] double octaveRatio();  // G = 10^(3/10)
[[nodiscard]] std::vector<Band> makeFractionalOctaveBands(int fraction, double fMin, double fMax);
[[nodiscard]] double nominalFrequency(double exactCenter, int fraction);
[[nodiscard]] std::string frequencyLabel(double hz);  // "31.5", "1k", "12.5k"

// Sums power from frequency cells into bands, weighting each cell by its fractional overlap with the band.
// Each input value must be the power contained in its cell [lower, upper) (not a density). The cells of a
// uniform FFT are [(k-1/2)df, (k+1/2)df).
class BandAggregator {
public:
    BandAggregator() = default;
    void configure(std::span<const Band> bands, std::span<const double> cellLower, std::span<const double> cellUpper);
    void configureUniform(std::span<const Band> bands, double binWidthHz, std::size_t numBins);

    void apply(std::span<const double> cellPower, std::span<double> bandPower) const;
    [[nodiscard]] std::size_t bandCount() const noexcept { return offsets_.empty() ? 0 : offsets_.size() - 1; }
    // A band narrower than two cells cannot be resolved by the underlying spectrum.
    [[nodiscard]] bool underResolved(std::size_t band) const { return under_.at(band); }

private:
    struct Contribution {
        std::uint32_t cell;
        double weight;
    };
    std::vector<std::uint32_t> offsets_;
    std::vector<Contribution> contrib_;
    std::vector<bool> under_;
};

}  // namespace aether::dsp
