// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/excitation.hpp"

#include "aether/dsp/fft.hpp"

#include <algorithm>
#include <stdexcept>

namespace aether::dsp {

std::vector<double> makeSweep(const SweepSpec& s, double fs) {
    if (!(s.fStart > 0.0 && s.fEnd > s.fStart && s.fEnd <= fs / 2.0 && s.seconds > 0.0))
        throw std::invalid_argument("invalid sweep parameters");
    const auto n = static_cast<std::size_t>(std::llround(s.seconds * fs));
    std::vector<double> x(n);
    const double T = s.seconds;
    const double k = std::log(s.fEnd / s.fStart);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / fs;
        const double phase = s.logarithmic ? kTwoPi * s.fStart * T / k * (std::exp(t * k / T) - 1.0)
                                           : kTwoPi * (s.fStart * t + (s.fEnd - s.fStart) * t * t / (2.0 * T));
        x[i] = s.amplitude * std::sin(phase);
    }
    double fin = s.fadeInSeconds, fout = s.fadeOutSeconds;
    if (fin < 0.0) fin = s.logarithmic ? std::min(0.05 * T, T * std::log(std::pow(2.0, 1.0 / 6.0)) / k) : std::min(0.05 * T, 0.01);
    if (fout < 0.0) fout = s.logarithmic ? std::min(0.02 * T, T * std::log(std::pow(2.0, 1.0 / 24.0)) / k) : std::min(0.02 * T, 0.005);
    const auto ni = static_cast<std::size_t>(fin * fs);
    const auto no = static_cast<std::size_t>(fout * fs);
    for (std::size_t i = 0; i < ni && i < n; ++i) x[i] *= 0.5 * (1.0 - std::cos(kPi * static_cast<double>(i) / static_cast<double>(ni)));
    for (std::size_t i = 0; i < no && i < n; ++i) x[n - 1 - i] *= 0.5 * (1.0 - std::cos(kPi * static_cast<double>(i) / static_cast<double>(no)));
    return x;
}

namespace {
double regWeight(double f, double lo, double hi) {
    // 1 inside the band, 0 well outside, smooth over half an octave.
    if (f >= lo && f <= hi) return 1.0;
    const double d = f < lo ? std::log2(lo / std::max(f, 1e-9)) : std::log2(f / hi);
    if (d >= 0.5) return 0.0;
    return 0.5 * (1.0 + std::cos(kPi * d / 0.5));
}
}  // namespace

std::vector<double> deconvolve(std::span<const double> y, std::span<const double> x, double fs, std::size_t outLength,
                               const DeconvolutionOptions& opt) {
    if (x.empty() || y.empty()) return {};
    const std::size_t n = nextPowerOfTwo(y.size() + x.size());
    auto fft = makeRealFft(n);
    std::vector<double> a(n, 0.0), b(n, 0.0);
    std::copy(x.begin(), x.end(), a.begin());
    std::copy(y.begin(), y.end(), b.begin());
    const std::size_t nb = n / 2 + 1;
    std::vector<Complex> X(nb), Y(nb);
    fft->forward(a.data(), X.data());
    fft->forward(b.data(), Y.data());
    double maxP = 0.0;
    for (const auto& v : X) maxP = std::max(maxP, std::norm(v));
    const double epsIn = maxP * dbToPower(opt.inBandRegularizationDb);
    const double epsOut = maxP * dbToPower(opt.outOfBandRegularizationDb);
    const double df = fs / static_cast<double>(n);
    for (std::size_t k = 0; k < nb; ++k) {
        const double w = regWeight(static_cast<double>(k) * df, opt.fLow, opt.fHigh);
        const double eps = w * epsIn + (1.0 - w) * epsOut;
        Y[k] = Y[k] * std::conj(X[k]) / (std::norm(X[k]) + eps + 1e-300);
    }
    std::vector<double> full(n);
    fft->inverse(Y.data(), full.data());
    const std::size_t pre = std::min(opt.preRollSamples, n / 2);
    std::vector<double> h(std::min(outLength, n));
    for (std::size_t i = 0; i < h.size(); ++i) h[i] = full[(i + n - pre) % n];
    return h;
}

std::vector<double> periodicDeconvolve(std::span<const double> y, std::span<const double> period, std::size_t skip,
                                       std::size_t* used) {
    const std::size_t p = period.size();
    if (p < 4 || y.size() < p * (skip + 1)) {
        if (used) *used = 0;
        return {};
    }
    const std::size_t m = y.size() / p - skip;
    std::vector<double> avg(p, 0.0);
    for (std::size_t r = 0; r < m; ++r)
        for (std::size_t i = 0; i < p; ++i) avg[i] += y[(skip + r) * p + i];
    for (double& v : avg) v /= static_cast<double>(m);
    if (used) *used = m;

    auto fft = makeRealFft(p);
    const std::size_t nb = p / 2 + 1;
    std::vector<Complex> X(nb), Y(nb);
    std::vector<double> per(period.begin(), period.end());
    fft->forward(per.data(), X.data());
    fft->forward(avg.data(), Y.data());
    double maxP = 0.0;
    for (const auto& v : X) maxP = std::max(maxP, std::norm(v));
    const double floor = maxP * 1e-10;
    for (std::size_t k = 0; k < nb; ++k) {
        const double px = std::norm(X[k]);
        Y[k] = px > floor ? Y[k] * std::conj(X[k]) / px : Complex{};
    }
    std::vector<double> h(p);
    fft->inverse(Y.data(), h.data());
    return h;
}

}  // namespace aether::dsp
