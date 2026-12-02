// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/biquad.hpp"

#include <algorithm>
#include <stdexcept>

namespace aether::dsp {

Complex BiquadCoeffs::response(double f, double fs) const {
    const Complex z1 = std::polar(1.0, -kTwoPi * f / fs);
    const Complex z2 = z1 * z1;
    return (b0 + b1 * z1 + b2 * z2) / (1.0 + a1 * z1 + a2 * z2);
}

BiquadCascade::BiquadCascade(std::vector<BiquadCoeffs> sections, double gain) { setSections(std::move(sections), gain); }

void BiquadCascade::setSections(std::vector<BiquadCoeffs> sections, double gain) {
    c_ = std::move(sections);
    s_.assign(c_.size(), {0.0, 0.0});
    gain_ = gain;
}

void BiquadCascade::reset() noexcept {
    for (auto& s : s_) s = {0.0, 0.0};
}

void BiquadCascade::process(const float* in, float* out, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) out[i] = static_cast<float>(process(static_cast<double>(in[i])));
}

void BiquadCascade::process(const double* in, double* out, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) out[i] = process(in[i]);
}

Complex BiquadCascade::response(double f, double fs) const {
    Complex h(gain_, 0.0);
    for (const auto& c : c_) h *= c.response(f, fs);
    return h;
}

namespace {

// Bilinear mapping of an analog pole/zero: z = (K + s) / (K - s), K = 2 fs.
Complex bilinear(Complex s, double fs) {
    const double k = 2.0 * fs;
    return (k + s) / (k - s);
}

double prewarp(double f, double fs) { return 2.0 * fs * std::tan(kPi * f / fs); }

// Normalised Butterworth prototype poles (left half plane, |p| = 1). Returns poles with Im >= 0 only;
// a pole with Im == 0 is real (odd orders).
std::vector<Complex> butterworthPrototypeUpper(int order) {
    std::vector<Complex> p;
    for (int k = 0; k < order; ++k) {
        const double theta = kPi / 2.0 + kPi * (2.0 * k + 1.0) / (2.0 * order);
        const Complex pole = std::polar(1.0, theta);
        if (pole.imag() > 1e-12)
            p.push_back(pole);
        else if (std::abs(pole.imag()) <= 1e-12)
            p.push_back(Complex(pole.real(), 0.0));
    }
    return p;
}

BiquadCascade lowHigh(int order, double fc, double fs, bool high) {
    if (order < 1 || order > 16) throw std::invalid_argument("Butterworth order must be 1..16");
    if (fc <= 0.0 || fc >= fs / 2.0) throw std::invalid_argument("cutoff must be within (0, fs/2)");
    const double wc = prewarp(fc, fs);
    std::vector<BiquadCoeffs> secs;
    for (Complex p : butterworthPrototypeUpper(order)) {
        const Complex z = bilinear(p * wc, fs);
        BiquadCoeffs c;
        if (p.imag() == 0.0) {
            c.b0 = 1.0;
            c.b1 = high ? -1.0 : 1.0;
            c.b2 = 0.0;
            c.a1 = -z.real();
            c.a2 = 0.0;
        } else {
            c.b0 = 1.0;
            c.b1 = high ? -2.0 : 2.0;
            c.b2 = 1.0;
            c.a1 = -2.0 * z.real();
            c.a2 = std::norm(z);
        }
        // unity gain at DC (low-pass) or Nyquist (high-pass)
        const double g = std::abs(c.response(high ? fs / 2.0 : 0.0, fs));
        c.b0 /= g;
        c.b1 /= g;
        c.b2 /= g;
        secs.push_back(c);
    }
    return BiquadCascade(std::move(secs));
}

}  // namespace

BiquadCascade butterworthLowpass(int order, double fc, double fs) { return lowHigh(order, fc, fs, false); }
BiquadCascade butterworthHighpass(int order, double fc, double fs) { return lowHigh(order, fc, fs, true); }

BiquadCascade butterworthBandpass(int order, double f1, double f2, double fs) {
    if (order < 1 || order > 8) throw std::invalid_argument("band-pass prototype order must be 1..8");
    if (!(f1 > 0.0 && f2 > f1 && f2 < fs / 2.0)) throw std::invalid_argument("invalid band-pass edges");
    const double w1 = prewarp(f1, fs);
    const double w2 = prewarp(f2, fs);
    const double w0sq = w1 * w2;
    const double bw = w2 - w1;

    // Low-pass to band-pass: each prototype pole p yields the roots of s^2 - p*B*s + w0^2 = 0.
    std::vector<Complex> bpUpper;
    for (int k = 0; k < order; ++k) {
        const double theta = kPi / 2.0 + kPi * (2.0 * k + 1.0) / (2.0 * order);
        const Complex p = std::polar(1.0, theta);
        const Complex pb = p * bw;
        const Complex disc = std::sqrt(pb * pb - 4.0 * w0sq);
        for (Complex s : {(pb + disc) / 2.0, (pb - disc) / 2.0})
            if (s.imag() > 0.0) bpUpper.push_back(s);
    }
    std::vector<BiquadCoeffs> secs;
    for (Complex s : bpUpper) {
        const Complex z = bilinear(s, fs);
        BiquadCoeffs c;
        c.b0 = 1.0;
        c.b1 = 0.0;
        c.b2 = -1.0;  // zeros at z = +1 and z = -1
        c.a1 = -2.0 * z.real();
        c.a2 = std::norm(z);
        secs.push_back(c);
    }
    BiquadCascade cascade(std::move(secs));
    // Normalise at the digital centre frequency (geometric mean of the edges).
    const double fcen = std::sqrt(f1 * f2);
    const double g = std::abs(cascade.response(fcen, fs));
    return BiquadCascade(cascade.sections(), 1.0 / g);
}

void filtfilt(BiquadCascade& filter, std::vector<double>& x) {
    filter.reset();
    filter.process(x.data(), x.data(), x.size());
    std::reverse(x.begin(), x.end());
    filter.reset();
    filter.process(x.data(), x.data(), x.size());
    std::reverse(x.begin(), x.end());
}

}  // namespace aether::dsp
