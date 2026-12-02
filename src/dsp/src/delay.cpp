// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/delay.hpp"

#include "aether/dsp/fft.hpp"
#include "aether/dsp/window.hpp"

#include <algorithm>

namespace aether::dsp {

namespace {

double bandWeight(double f, double lo, double hi) {
    if (f <= 0.0) return 0.0;
    if (f < lo) {
        if (f <= lo / 2.0) return 0.0;
        return 0.5 * (1.0 + std::cos(kPi * std::log2(lo / f)));
    }
    if (f > hi) {
        if (f >= hi * 2.0) return 0.0;
        return 0.5 * (1.0 + std::cos(kPi * std::log2(f / hi)));
    }
    return 1.0;
}

template <class T>
DelayEstimate run(std::span<const T> ref, std::span<const T> meas, double fs, const DelayFinderConfig& cfg) {
    DelayEstimate est;
    const std::size_t len = std::min(ref.size(), meas.size());
    if (len < 64 || fs <= 0.0) return est;
    const std::size_t n = nextPowerOfTwo(2 * len);
    auto fft = makeRealFft(n);
    const auto taper = makeWindow(WindowType::Tukey, len, 0.1, false);

    std::vector<double> a(n, 0.0), b(n, 0.0);
    for (std::size_t i = 0; i < len; ++i) {
        a[i] = static_cast<double>(ref[i]) * taper[i];
        b[i] = static_cast<double>(meas[i]) * taper[i];
    }
    const std::size_t nb = n / 2 + 1;
    std::vector<Complex> x(nb), y(nb);
    fft->forward(a.data(), x.data());
    fft->forward(b.data(), y.data());

    // Smooth |X|^2 slightly across frequency to stabilise the division for single-frame estimates.
    std::vector<double> pxx(nb);
    for (std::size_t k = 0; k < nb; ++k) pxx[k] = std::norm(x[k]);
    std::vector<double> sm(nb);
    const std::size_t half = 4;
    double acc = 0.0;
    for (std::size_t k = 0; k < std::min(nb, half + 1); ++k) acc += pxx[k];
    for (std::size_t k = 0; k < nb; ++k) {
        const std::size_t lo = k > half ? k - half : 0;
        const std::size_t hi = std::min(nb - 1, k + half);
        sm[k] = std::max(acc, 0.0) / static_cast<double>(hi - lo + 1);
        if (k + half + 1 < nb) acc += pxx[k + half + 1];
        if (k >= half) acc -= pxx[k - half];
    }
    double mean = 0.0;
    for (double v : sm) mean += v;
    mean /= static_cast<double>(nb);
    const double eps = 1e-6 * mean + 1e-300;
    const double df = fs / static_cast<double>(n);
    std::vector<Complex> h(nb);
    for (std::size_t k = 0; k < nb; ++k) {
        const double w = bandWeight(static_cast<double>(k) * df, cfg.fLow, std::min(cfg.fHigh, fs / 2.0));
        h[k] = w == 0.0 ? Complex{} : w * std::conj(x[k]) * y[k] / (sm[k] + eps);
    }
    h[0] = 0.0;
    h[nb - 1] = 0.0;
    std::vector<double> ir(n);
    fft->inverse(h.data(), ir.data());

    const auto maxLag = static_cast<long long>(std::min<double>(cfg.maxDelaySeconds * fs, static_cast<double>(len) - 1.0));
    auto lagToIndex = [&](long long lag) { return static_cast<std::size_t>(lag >= 0 ? lag : static_cast<long long>(n) + lag); };
    long long best = 0;
    double bestAbs = -1.0;
    for (long long lag = -maxLag; lag <= maxLag; ++lag) {
        const double v = std::abs(ir[lagToIndex(lag)]);
        if (v > bestAbs) {
            bestAbs = v;
            best = lag;
        }
    }
    if (bestAbs <= 0.0) return est;

    const double ym = std::abs(ir[lagToIndex(best - 1)]);
    const double y0 = bestAbs;
    const double yp = std::abs(ir[lagToIndex(best + 1)]);
    const double denom = ym - 2.0 * y0 + yp;
    const double frac = denom != 0.0 ? std::clamp(0.5 * (ym - yp) / denom, -0.5, 0.5) : 0.0;

    // Peak region excluded from the noise statistics: covers the main lobe of the band-limited peak.
    const auto excl = static_cast<long long>(std::ceil(std::max(0.002, 1.0 / cfg.fLow) * fs));
    double noise = 0.0;
    std::size_t count = 0;
    double second = 0.0;
    for (long long lag = -maxLag; lag <= maxLag; ++lag) {
        if (std::llabs(lag - best) <= excl) continue;
        const double v = ir[lagToIndex(lag)];
        noise += v * v;
        ++count;
        second = std::max(second, std::abs(v));
    }
    const double rms = count ? std::sqrt(noise / static_cast<double>(count)) : 0.0;
    est.peakToNoiseDb = rms > 0.0 ? amplitudeToDb(y0 / rms) : 120.0;
    est.secondaryRatioDb = second > 0.0 ? amplitudeToDb(y0 / second) : 120.0;
    est.delaySamples = static_cast<double>(best) + frac;
    est.delaySeconds = est.delaySamples / fs;
    est.inverted = ir[lagToIndex(best)] < 0.0;
    const double c1 = std::clamp((est.peakToNoiseDb - 12.0) / 18.0, 0.0, 1.0);
    const double c2 = std::clamp(est.secondaryRatioDb / 6.0, 0.0, 1.0);
    est.confidence = c1 * c2;
    // A peak at the edge of the search range is most likely the flank of a peak outside it (delay longer than
    // the range): not a valid estimate however strong it is.
    est.atSearchLimit = std::llabs(best) >= maxLag - 1;
    est.valid = est.confidence >= kMinDelayConfidence && !est.atSearchLimit;
    return est;
}

}  // namespace

DelayEstimate findDelay(std::span<const float> r, std::span<const float> m, double fs, const DelayFinderConfig& c) {
    return run(r, m, fs, c);
}
DelayEstimate findDelay(std::span<const double> r, std::span<const double> m, double fs, const DelayFinderConfig& c) {
    return run(r, m, fs, c);
}

}  // namespace aether::dsp
