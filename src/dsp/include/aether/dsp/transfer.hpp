// SPDX-License-Identifier: GPL-3.0-or-later
//
// Dual-channel transfer-function estimation.
//
// For each frame the reference x (system input) and measurement y (system output) are windowed and
// transformed; the auto-spectra Gxx = |X|^2, Gyy = |Y|^2 and the cross-spectrum Gxy = conj(X)*Y are
// averaged over frames (vector averaging). Then
//     H1(f)      = Gxy / Gxx
//     coherence  = |Gxy|^2 / (Gxx * Gyy)          (magnitude-squared coherence, 0..1)
// H1 is unbiased by noise on the measurement channel. A pure delay y(t) = x(t - T) gives H = exp(-j 2 pi f T):
// negative phase slope and a group delay of +T. Delay compensation delays the reference by D, which
// multiplies H by exp(+j 2 pi f D).
//
// Polar averaging (optional) averages the per-frame magnitude (in dB) and phase (circular mean) of
// H_i = Y_i/X_i separately; coherence is always derived from the vector-averaged spectra.
#pragma once

#include "aether/dsp/averaging.hpp"
#include "aether/dsp/spectrum.hpp"

#include <memory>
#include <span>
#include <vector>

namespace aether::dsp {

enum class TfAveraging { Vector, Polar };  // Vector = "complex" averaging of cross-spectra

// Averaged spectra on an arbitrary (possibly multi-resolution) frequency grid.
struct TransferSpectra {
    std::vector<double> freq;
    std::vector<double> cellLo, cellHi;  // frequency cell of every point (used for banding)
    std::vector<double> gxx, gyy;        // Parseval-normalised power in the cell
    std::vector<Complex> gxy;            // cross-spectrum, same normalisation
    std::vector<Complex> hPolar;         // polar-averaged H (only when polar == true)
    bool polar = false;
    std::size_t frames = 0;  // smallest number of frames contributing to any point
    void clear();
    [[nodiscard]] std::size_t size() const noexcept { return freq.size(); }
};

class TransferAccumulator {
public:
    void configure(std::size_t fftSize, WindowType window, AverageMode mode, std::size_t fifoFrames, double alpha,
                   TfAveraging averaging);
    void reset();
    // ref and meas point to fftSize time-aligned samples each. refDelaySamples (0 <= d < 1 normally) is an
    // additional fractional delay of the reference applied to this frame only (cross-spectrum rotated by
    // e^{+j 2 pi k d / N}); used to follow clock drift between two devices frame by frame.
    void addFrame(const float* ref, const float* meas, double refDelaySamples = 0.0);

    [[nodiscard]] std::size_t fftSize() const noexcept { return n_; }
    [[nodiscard]] std::size_t bins() const noexcept { return n_ / 2 + 1; }
    [[nodiscard]] std::size_t frames() const noexcept { return axx_.frames(); }

    // Appends averaged spectra for bins [kLo, kHi) to dst.
    void appendSpectra(std::size_t kLo, std::size_t kHi, double fs, TransferSpectra& dst) const;

private:
    std::size_t n_ = 0;
    TfAveraging avg_ = TfAveraging::Vector;
    std::unique_ptr<FrameSpectrum> spec_;
    std::vector<Complex> x_, y_, pxy_, ph_;
    std::vector<double> pxx_, pyy_, db_;
    SpectralAverager<double> axx_, ayy_, adb_;
    SpectralAverager<Complex> axy_, aph_;
    mutable std::vector<double> oxx_, oyy_, odb_;
    mutable std::vector<Complex> oxy_, oph_;
};

// Multi-time-window (MTW) layout: long FFTs for low frequencies, short FFTs for high frequencies, giving a
// roughly constant relative resolution. Window k covers [fLo, fHi) using bins [kLo, kHi) of its FFT.
struct MtwWindow {
    std::size_t fftSize = 0;
    std::size_t kLo = 0, kHi = 0;
    double fLo = 0.0, fHi = 0.0;
};

// longestSeconds: length of the longest time window. resolution: crossover at f = resolution * fs / N
// (relative bin spacing df/f <= 1/resolution above each crossover).
[[nodiscard]] std::vector<MtwWindow> designMultiTimeWindows(double fs, double longestSeconds = 0.68,
                                                            std::size_t minFftSize = 128, double resolution = 30.0);

struct TransferCurves {
    std::vector<double> freq;
    std::vector<double> magnitudeDb;
    std::vector<double> phaseDeg;     // wrapped to (-180, 180]
    std::vector<double> coherence;    // magnitude-squared coherence 0..1
    std::vector<double> groupDelayMs;
    std::vector<Complex> h;           // complex response after delay compensation
};

struct TransferDeriveOptions {
    double smoothingFraction = 0.0;  // b of 1/b-octave smoothing, 0 = none
    double extraDelaySeconds = 0.0;  // additional (fractional) delay compensation
    bool invertPolarity = false;
};

// Derives display curves (H, magnitude, phase, coherence, group delay) from averaged spectra.
void deriveTransfer(const TransferSpectra& s, const TransferDeriveOptions& opt, TransferCurves& out);

// Group delay from a complex response on an increasing frequency grid: -d(phase)/d(omega), computed from
// arg(H[i+1] * conj(H[i-1])) so it is insensitive to phase wrapping. Result in seconds.
[[nodiscard]] std::vector<double> groupDelay(std::span<const double> freq, std::span<const Complex> h);
// Unwraps a phase sequence in radians.
[[nodiscard]] std::vector<double> unwrapPhase(std::span<const double> phase);

// Impulse response from uniform-grid spectra (bins 0..N/2) of a fixed FFT: h = IFFT(Gxy/Gxx). The result is
// circularly shifted so that t = 0 lies at index N/2 (index i <-> time (i - N/2)/fs).
[[nodiscard]] std::vector<double> impulseFromSpectra(std::span<const Complex> gxy, std::span<const double> gxx,
                                                     std::size_t fftSize, double fs, double extraDelaySeconds = 0.0,
                                                     bool invertPolarity = false);

}  // namespace aether::dsp
