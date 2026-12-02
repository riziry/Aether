// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/transfer.hpp"

#include "aether/dsp/smoothing.hpp"

#include <algorithm>
#include <numeric>

namespace aether::dsp {

void TransferSpectra::clear() {
    freq.clear();
    cellLo.clear();
    cellHi.clear();
    gxx.clear();
    gyy.clear();
    gxy.clear();
    hPolar.clear();
    polar = false;
    frames = 0;
}

void TransferAccumulator::configure(std::size_t n, WindowType window, AverageMode mode, std::size_t fifoFrames,
                                    double alpha, TfAveraging averaging) {
    n_ = n;
    avg_ = averaging;
    spec_ = std::make_unique<FrameSpectrum>(n, window);
    const std::size_t nb = n / 2 + 1;
    x_.assign(nb, {});
    y_.assign(nb, {});
    pxy_.assign(nb, {});
    pxx_.assign(nb, 0.0);
    pyy_.assign(nb, 0.0);
    // One FIFO layout for every averaged quantity: H = Gxy/Gxx and the coherence are ratios of averages and are
    // only valid when all of them cover the same frames. The layout is sized for the largest element type.
    const std::size_t budget = SpectralAverager<double>::kDefaultBudgetBytes;
    const std::size_t slots = SpectralAverager<Complex>::fifoSlots(nb, sizeof(Complex), budget);
    axx_.configure(nb, mode, fifoFrames, alpha, budget, slots);
    ayy_.configure(nb, mode, fifoFrames, alpha, budget, slots);
    axy_.configure(nb, mode, fifoFrames, alpha, budget, slots);
    if (averaging == TfAveraging::Polar) {
        db_.assign(nb, 0.0);
        ph_.assign(nb, {});
        adb_.configure(nb, mode, fifoFrames, alpha, budget, slots);
        aph_.configure(nb, mode, fifoFrames, alpha, budget, slots);
    } else {
        db_.clear();
        ph_.clear();
        adb_ = {};
        aph_ = {};
    }
}

void TransferAccumulator::reset() {
    axx_.reset();
    ayy_.reset();
    axy_.reset();
    if (avg_ == TfAveraging::Polar) {
        adb_.reset();
        aph_.reset();
    }
}

void TransferAccumulator::addFrame(const float* ref, const float* meas, double refDelaySamples) {
    spec_->transform(ref, x_.data());
    spec_->transform(meas, y_.data());
    const std::size_t nb = bins();
    const double scale = 1.0 / (static_cast<double>(n_) * spec_->window().sumSquares);
    for (std::size_t k = 0; k < nb; ++k) {
        const double c = (k == 0 || k == nb - 1) ? scale : 2.0 * scale;
        const double xr = x_[k].real(), xi = x_[k].imag();
        const double yr = y_[k].real(), yi = y_[k].imag();
        pxx_[k] = c * (xr * xr + xi * xi);
        pyy_[k] = c * (yr * yr + yi * yi);
        // conj(X) * Y
        pxy_[k] = Complex(c * (xr * yr + xi * yi), c * (xr * yi - xi * yr));
    }
    if (refDelaySamples != 0.0) {
        // Reading the reference d samples late means X_read = X e^{+j w d}; undo it on the cross-spectrum.
        const double w = kTwoPi * refDelaySamples / static_cast<double>(n_);
        for (std::size_t k = 0; k < nb; ++k) pxy_[k] *= std::polar(1.0, w * static_cast<double>(k));
    }
    axx_.add(pxx_);
    ayy_.add(pyy_);
    axy_.add(pxy_);
    if (avg_ == TfAveraging::Polar) {
        double meanX = 0.0;
        for (double v : pxx_) meanX += v;
        const double eps = 1e-12 * meanX / static_cast<double>(nb) + 1e-300;
        for (std::size_t k = 0; k < nb; ++k) {
            db_[k] = 10.0 * std::log10((pyy_[k] + eps) / (pxx_[k] + eps));
            const double m = std::abs(pxy_[k]);
            ph_[k] = m > 0.0 ? pxy_[k] / m : Complex(1.0, 0.0);
        }
        adb_.add(db_);
        aph_.add(ph_);
    }
}

void TransferAccumulator::appendSpectra(std::size_t kLo, std::size_t kHi, double fs, TransferSpectra& dst) const {
    const std::size_t nb = bins();
    kHi = std::min(kHi, nb);
    if (kLo >= kHi) return;
    oxx_.resize(nb);
    oyy_.resize(nb);
    oxy_.resize(nb);
    axx_.average(oxx_);
    ayy_.average(oyy_);
    axy_.average(oxy_);
    const bool polar = avg_ == TfAveraging::Polar;
    if (polar) {
        odb_.resize(nb);
        oph_.resize(nb);
        adb_.average(odb_);
        aph_.average(oph_);
    }
    dst.polar = polar;
    const double df = fs / static_cast<double>(n_);
    for (std::size_t k = kLo; k < kHi; ++k) {
        const double f = static_cast<double>(k) * df;
        dst.freq.push_back(f);
        dst.cellLo.push_back(std::max(0.0, f - df / 2.0));
        dst.cellHi.push_back(f + df / 2.0);
        dst.gxx.push_back(oxx_[k]);
        dst.gyy.push_back(oyy_[k]);
        dst.gxy.push_back(oxy_[k]);
        if (polar) {
            const double a = std::abs(oph_[k]);
            const Complex unit = a > 0.0 ? oph_[k] / a : Complex(1.0, 0.0);
            dst.hPolar.push_back(dbToAmplitude(odb_[k]) * unit);
        }
    }
    const std::size_t fr = frames();
    dst.frames = dst.frames == 0 ? fr : std::min(dst.frames, fr);
}

std::vector<MtwWindow> designMultiTimeWindows(double fs, double longestSeconds, std::size_t minFftSize,
                                              double resolution) {
    std::vector<MtwWindow> w;
    std::size_t n = nextPowerOfTwo(static_cast<std::size_t>(std::llround(longestSeconds * fs)));
    if (n < 2 * minFftSize) n = 2 * minFftSize;
    for (; n >= minFftSize; n /= 2) w.push_back({n, 0, 0, 0.0, 0.0});
    for (std::size_t i = 0; i < w.size(); ++i) {
        const double df = fs / static_cast<double>(w[i].fftSize);
        w[i].fLo = i == 0 ? 0.0 : w[i - 1].fHi;
        w[i].fHi = i + 1 == w.size() ? fs / 2.0 + df : std::min(fs / 2.0, resolution * fs / static_cast<double>(w[i + 1].fftSize));
        w[i].kLo = i == 0 ? 1 : static_cast<std::size_t>(std::ceil(w[i].fLo / df - 1e-9));
        w[i].kHi = std::min(w[i].fftSize / 2 + 1, static_cast<std::size_t>(std::ceil(w[i].fHi / df - 1e-9)));
        if (i + 1 == w.size()) w[i].kHi = w[i].fftSize / 2 + 1;
    }
    // Drop windows that ended up empty (very low sample rates / large minimum sizes).
    std::erase_if(w, [](const MtwWindow& m) { return m.kHi <= m.kLo; });
    return w;
}

std::vector<double> unwrapPhase(std::span<const double> phase) {
    std::vector<double> out(phase.begin(), phase.end());
    double offset = 0.0;
    for (std::size_t i = 1; i < out.size(); ++i) {
        const double d = phase[i] - phase[i - 1];
        if (d > kPi)
            offset -= kTwoPi * std::round(d / kTwoPi);
        else if (d < -kPi)
            offset += kTwoPi * std::round(-d / kTwoPi);
        out[i] = phase[i] + offset;
    }
    return out;
}

std::vector<double> groupDelay(std::span<const double> f, std::span<const Complex> h) {
    const std::size_t n = std::min(f.size(), h.size());
    std::vector<double> gd(n, 0.0);
    if (n < 3) return gd;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t a = i == 0 ? 0 : i - 1;
        const std::size_t b = i + 1 == n ? n - 1 : i + 1;
        const double dw = kTwoPi * (f[b] - f[a]);
        if (dw <= 0.0) continue;
        const double dphi = std::arg(h[b] * std::conj(h[a]));
        gd[i] = -dphi / dw;
    }
    return gd;
}

void deriveTransfer(const TransferSpectra& s, const TransferDeriveOptions& opt, TransferCurves& out) {
    const std::size_t n = s.size();
    out.freq = s.freq;
    out.h.resize(n);
    out.magnitudeDb.resize(n);
    out.phaseDeg.resize(n);
    out.coherence.resize(n);

    std::vector<double> gxx = s.gxx, gyy = s.gyy;
    std::vector<Complex> gxy = s.gxy, hp = s.hPolar;
    const bool polar = s.polar && hp.size() == n;
    // Delay compensation and polarity first: smoothing a cross-spectrum whose phase still rotates with
    // frequency would bias both phase and magnitude.
    const double pol = opt.invertPolarity ? -1.0 : 1.0;
    if (opt.extraDelaySeconds != 0.0 || opt.invertPolarity) {
        for (std::size_t i = 0; i < n; ++i) {
            const Complex rot = pol * std::polar(1.0, kTwoPi * s.freq[i] * opt.extraDelaySeconds);
            gxy[i] *= rot;
            if (polar) hp[i] *= rot;
        }
    }
    if (opt.smoothingFraction > 0.0 && n > 2) {
        FractionalOctaveSmoother sm;
        sm.configure(s.freq, opt.smoothingFraction);
        std::vector<double> tmp(n);
        std::vector<Complex> ctmp(n);
        sm.apply(std::span<const double>(gxx), tmp);
        gxx.swap(tmp);
        sm.apply(std::span<const double>(gyy), tmp);
        gyy.swap(tmp);
        sm.apply(std::span<const Complex>(gxy), ctmp);
        gxy.swap(ctmp);
        if (polar) {
            sm.apply(std::span<const Complex>(hp), ctmp);
            hp.swap(ctmp);
        }
    }
    double meanX = 0.0;
    for (double v : gxx) meanX += v;
    meanX = n ? meanX / static_cast<double>(n) : 0.0;
    const double eps = 1e-15 * meanX + 1e-300;
    for (std::size_t i = 0; i < n; ++i) {
        const Complex h = polar ? hp[i] : gxy[i] / (gxx[i] + eps);
        out.h[i] = h;
        out.magnitudeDb[i] = amplitudeToDb(std::abs(h));
        out.phaseDeg[i] = radToDeg(std::arg(h));
        const double den = gxx[i] * gyy[i];
        out.coherence[i] = den > 0.0 ? std::clamp(std::norm(gxy[i]) / den, 0.0, 1.0) : 0.0;
    }
    const auto gd = groupDelay(out.freq, out.h);
    out.groupDelayMs.resize(n);
    for (std::size_t i = 0; i < n; ++i) out.groupDelayMs[i] = gd[i] * 1000.0;
}

std::vector<double> impulseFromSpectra(std::span<const Complex> gxy, std::span<const double> gxx, std::size_t n,
                                       double fs, double extraDelay, bool invert) {
    const std::size_t nb = n / 2 + 1;
    std::vector<double> ir(n, 0.0);
    if (gxy.size() < nb || gxx.size() < nb) return ir;
    double meanX = 0.0;
    for (std::size_t k = 0; k < nb; ++k) meanX += gxx[k];
    meanX /= static_cast<double>(nb);
    const double eps = 1e-9 * meanX + 1e-300;  // regularisation where the reference has no energy
    std::vector<Complex> h(nb);
    const double pol = invert ? -1.0 : 1.0;
    for (std::size_t k = 0; k < nb; ++k) {
        Complex v = pol * gxy[k] / (gxx[k] + eps);
        if (extraDelay != 0.0) v *= std::polar(1.0, kTwoPi * (static_cast<double>(k) * fs / static_cast<double>(n)) * extraDelay);
        h[k] = v;
    }
    h[0] = Complex(h[0].real(), 0.0);
    h[nb - 1] = Complex(h[nb - 1].real(), 0.0);
    std::vector<double> t(n);
    auto fft = makeRealFft(n);
    fft->inverse(h.data(), t.data());
    for (std::size_t i = 0; i < n; ++i) ir[(i + n / 2) % n] = t[i];
    return ir;
}

}  // namespace aether::dsp
