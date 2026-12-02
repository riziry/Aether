// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/spectrum.hpp"

#include <stdexcept>

namespace aether::dsp {

FrameSpectrum::FrameSpectrum(std::size_t n, WindowType window, double windowParam)
    : n_(n), type_(window), fft_(makeRealFft(n)), window_(makeWindow(window, n, windowParam)), buf_(n), spec_(n / 2 + 1) {
    props_ = windowProperties(window_);
}

void FrameSpectrum::transform(const float* x, Complex* out) {
    for (std::size_t i = 0; i < n_; ++i) buf_[i] = static_cast<double>(x[i]) * window_[i];
    fft_->forward(buf_.data(), out);
}

void FrameSpectrum::transform(const double* x, Complex* out) {
    for (std::size_t i = 0; i < n_; ++i) buf_[i] = x[i] * window_[i];
    fft_->forward(buf_.data(), out);
}

void FrameSpectrum::powerFromSpectrum(const Complex* spec, double* out) const {
    const double scale = 1.0 / (static_cast<double>(n_) * props_.sumSquares);
    const std::size_t nb = bins();
    for (std::size_t k = 0; k < nb; ++k) {
        const double re = spec[k].real();
        const double im = spec[k].imag();
        const double c = (k == 0 || k == nb - 1) ? 1.0 : 2.0;
        out[k] = c * (re * re + im * im) * scale;
    }
}

void FrameSpectrum::power(const float* x, double* out) {
    transform(x, spec_.data());
    powerFromSpectrum(spec_.data(), out);
}

void FrameSpectrum::power(const double* x, double* out) {
    transform(x, spec_.data());
    powerFromSpectrum(spec_.data(), out);
}

std::vector<double> binFrequencies(std::size_t fftSize, double sampleRate) {
    std::vector<double> f(fftSize / 2 + 1);
    const double df = sampleRate / static_cast<double>(fftSize);
    for (std::size_t k = 0; k < f.size(); ++k) f[k] = static_cast<double>(k) * df;
    return f;
}

int mainLobeHalfWidthBins(WindowType type) {
    switch (type) {
        case WindowType::Rectangular: return 1;
        case WindowType::Bartlett:
        case WindowType::Hann:
        case WindowType::Hamming:
        case WindowType::Tukey: return 2;
        case WindowType::Blackman: return 3;
        case WindowType::BlackmanHarris:
        case WindowType::Nuttall:
        case WindowType::Kaiser: return 4;
        case WindowType::FlatTop: return 5;
    }
    return 3;
}

double HarmonicAnalysis::thdDb() const { return amplitudeToDb(thdRatio); }
double HarmonicAnalysis::thdnDb() const { return amplitudeToDb(thdnRatio); }

HarmonicAnalysis analyzeHarmonics(std::span<const double> p, double fs, WindowType window, double f0, int maxHarmonic,
                                  double fMin, double fMax) {
    HarmonicAnalysis r;
    if (p.size() < 8 || fs <= 0.0) return r;
    const std::size_t n = (p.size() - 1) * 2;
    const double df = fs / static_cast<double>(n);
    const int lobe = mainLobeHalfWidthBins(window);
    const auto nb = static_cast<long>(p.size());
    auto clampBin = [&](long b) { return std::clamp<long>(b, 1, nb - 1); };

    const long lo = clampBin(static_cast<long>(std::ceil(fMin / df)));
    const long hi = clampBin(static_cast<long>(std::floor(std::min(fMax, fs / 2.0) / df)));
    if (hi <= lo) return r;

    long peak = -1;
    if (f0 > 0.0) {
        const long guess = clampBin(std::lround(f0 / df));
        peak = guess;
        for (long b = clampBin(guess - lobe); b <= clampBin(guess + lobe); ++b)
            if (p[static_cast<std::size_t>(b)] > p[static_cast<std::size_t>(peak)]) peak = b;
    } else {
        for (long b = lo; b <= hi; ++b)
            if (peak < 0 || p[static_cast<std::size_t>(b)] > p[static_cast<std::size_t>(peak)]) peak = b;
    }
    if (peak < 0) return r;

    auto lobePower = [&](long center, double* centroidHz) {
        double s = 0.0, m = 0.0;
        for (long b = clampBin(center - lobe); b <= clampBin(center + lobe); ++b) {
            s += p[static_cast<std::size_t>(b)];
            m += p[static_cast<std::size_t>(b)] * static_cast<double>(b);
        }
        if (centroidHz) *centroidHz = s > 0.0 ? (m / s) * df : static_cast<double>(center) * df;
        return s;
    };

    double fund = 0.0;
    const double p1 = lobePower(peak, &fund);
    if (p1 <= kMinPower) return r;
    r.fundamentalHz = fund;
    r.fundamentalPower = p1;

    double harmonicSum = 0.0;
    for (int h = 2; h <= maxHarmonic; ++h) {
        const double fh = fund * h;
        if (fh >= fs / 2.0 - lobe * df) break;
        const long guess = clampBin(std::lround(fh / df));
        long best = guess;
        for (long b = clampBin(guess - 2); b <= clampBin(guess + 2); ++b)
            if (p[static_cast<std::size_t>(b)] > p[static_cast<std::size_t>(best)]) best = b;
        const double ph = lobePower(best, nullptr);
        harmonicSum += ph;
        r.harmonicHz.push_back(fh);
        r.harmonicDbRel.push_back(powerToDb(ph / p1));
    }

    double total = 0.0;
    for (long b = lo; b <= hi; ++b) total += p[static_cast<std::size_t>(b)];
    r.thdRatio = std::sqrt(harmonicSum / p1);
    r.thdnRatio = std::sqrt(std::max(0.0, total - p1) / p1);
    r.valid = true;
    return r;
}

}  // namespace aether::dsp
