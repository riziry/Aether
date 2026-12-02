// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/fft.hpp"
#include "aether/dsp/window.hpp"

#include <memory>
#include <span>
#include <vector>

namespace aether::dsp {

// Windowed single-frame spectrum.
//
// Power normalisation (Parseval): P[k] = c_k * |X[k]|^2 / (N * sum(w^2)), c_k = 1 at DC/Nyquist, 2 otherwise.
// With this scaling the sum of P[k] over all bins equals the mean square of the signal, for noise and for
// tones alike, so fractional-octave band powers and broadband levels are obtained by plain summation.
//
// For a narrow-band ("line") display that reads the true level of a stationary sine, multiply P[k] by the
// window's ENBW (in bins): a bin-centred sine of amplitude A then reads A^2/2 = its mean square.
class FrameSpectrum {
public:
    FrameSpectrum(std::size_t n, WindowType window, double windowParam = -1.0);

    [[nodiscard]] std::size_t size() const noexcept { return n_; }
    [[nodiscard]] std::size_t bins() const noexcept { return n_ / 2 + 1; }
    [[nodiscard]] WindowType windowType() const noexcept { return type_; }
    [[nodiscard]] const WindowProperties& window() const noexcept { return props_; }
    [[nodiscard]] std::span<const double> windowCoefficients() const noexcept { return window_; }
    [[nodiscard]] double sineCorrection() const noexcept { return props_.enbwBins; }

    // Windowed forward transform of n samples (unnormalised complex spectrum, bins() values).
    void transform(const float* x, Complex* out);
    void transform(const double* x, Complex* out);

    // One-sided Parseval-normalised power per bin.
    void power(const float* x, double* out);
    void power(const double* x, double* out);
    // Converts a complex spectrum produced by transform() into Parseval-normalised power.
    void powerFromSpectrum(const Complex* spec, double* out) const;

private:
    std::size_t n_;
    WindowType type_;
    std::unique_ptr<RealFft> fft_;
    std::vector<double> window_;
    std::vector<double> buf_;
    std::vector<Complex> spec_;
    WindowProperties props_;
};

[[nodiscard]] std::vector<double> binFrequencies(std::size_t fftSize, double sampleRate);

// Approximate half width (in bins) of the main lobe, used to integrate the power of a tone.
[[nodiscard]] int mainLobeHalfWidthBins(WindowType type);

struct HarmonicAnalysis {
    bool valid = false;
    double fundamentalHz = 0.0;
    double fundamentalPower = 0.0;          // mean square
    std::vector<double> harmonicHz;         // H2..Hn
    std::vector<double> harmonicDbRel;      // level relative to the fundamental (dB)
    double thdRatio = 0.0;                  // sqrt(sum Ph / P1)
    double thdnRatio = 0.0;                 // sqrt((Ptotal - P1) / P1), band limited
    [[nodiscard]] double thdPercent() const { return 100.0 * thdRatio; }
    [[nodiscard]] double thdDb() const;
    [[nodiscard]] double thdnPercent() const { return 100.0 * thdnRatio; }
    [[nodiscard]] double thdnDb() const;
};

// binPower: Parseval-normalised power spectrum (bins = N/2+1). fundamentalHz <= 0 selects the strongest
// component in [fMin, fMax]. The total for THD+N is integrated over [fMin, fMax].
[[nodiscard]] HarmonicAnalysis analyzeHarmonics(std::span<const double> binPower, double sampleRate,
                                                WindowType window, double fundamentalHz = 0.0,
                                                int maxHarmonic = 10, double fMin = 20.0, double fMax = 20000.0);

}  // namespace aether::dsp
