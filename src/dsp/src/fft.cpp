// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/fft.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

extern "C" {
#include "kiss_fft.h"
#include "kiss_fftr.h"
}

static_assert(sizeof(kiss_fft_cpx) == sizeof(aether::dsp::Complex), "kiss_fft_scalar must be double");

namespace aether::dsp {

void RealFft::forward(std::span<const double> in, std::span<Complex> out) {
    if (in.size() != n_ || out.size() < bins()) throw std::invalid_argument("RealFft::forward: size mismatch");
    forward(in.data(), out.data());
}

void RealFft::inverse(std::span<const Complex> in, std::span<double> out) {
    if (in.size() < bins() || out.size() != n_) throw std::invalid_argument("RealFft::inverse: size mismatch");
    inverse(in.data(), out.data());
}

namespace {

// ---------------------------------------------------------------------------------------------
// Native radix-2 implementation (reference / fallback). Complex arithmetic is written out
// explicitly: std::complex multiplication goes through the slow IEEE-compliant __muldc3 path.
// ---------------------------------------------------------------------------------------------
class NativeComplexFft final : public ComplexFft {
public:
    explicit NativeComplexFft(std::size_t n) : ComplexFft(n), twr_(n / 2), twi_(n / 2), rev_(n), scratch_(n) {
        if (!isPowerOfTwo(n)) throw std::invalid_argument("native FFT requires a power-of-two size");
        for (std::size_t k = 0; k < n / 2; ++k) {
            const double a = -kTwoPi * static_cast<double>(k) / static_cast<double>(n);
            twr_[k] = std::cos(a);
            twi_[k] = std::sin(a);
        }
        unsigned bits = 0;
        while ((std::size_t{1} << bits) < n) ++bits;
        for (std::size_t i = 0; i < n; ++i) {
            std::size_t r = 0;
            for (unsigned b = 0; b < bits; ++b)
                if (i & (std::size_t{1} << b)) r |= std::size_t{1} << (bits - 1 - b);
            rev_[i] = static_cast<std::uint32_t>(r);
        }
    }

    void forward(const Complex* in, Complex* out) override { run(in, out, false); }
    void inverse(const Complex* in, Complex* out) override { run(in, out, true); }

private:
    void run(const Complex* in, Complex* out, bool inv) {
        const std::size_t n = n_;
        Complex* dst = (in == out) ? scratch_.data() : out;
        for (std::size_t i = 0; i < n; ++i) dst[rev_[i]] = in[i];
        auto* d = reinterpret_cast<double*>(dst);
        const double sgn = inv ? -1.0 : 1.0;
        for (std::size_t len = 2; len <= n; len <<= 1) {
            const std::size_t half = len >> 1;
            const std::size_t step = n / len;
            for (std::size_t i = 0; i < n; i += len) {
                for (std::size_t j = 0; j < half; ++j) {
                    const double wr = twr_[j * step];
                    const double wi = sgn * twi_[j * step];
                    double* u = d + 2 * (i + j);
                    double* v = d + 2 * (i + j + half);
                    const double vr = v[0] * wr - v[1] * wi;
                    const double vi = v[0] * wi + v[1] * wr;
                    v[0] = u[0] - vr;
                    v[1] = u[1] - vi;
                    u[0] += vr;
                    u[1] += vi;
                }
            }
        }
        if (inv) {
            const double s = 1.0 / static_cast<double>(n);
            for (std::size_t i = 0; i < 2 * n; ++i) d[i] *= s;
        }
        if (dst != out) std::memcpy(static_cast<void*>(out), dst, n * sizeof(Complex));
    }

    std::vector<double> twr_, twi_;
    std::vector<std::uint32_t> rev_;
    std::vector<Complex> scratch_;
};

// Real FFT of size N computed with one complex FFT of size N/2 plus a split step.
class NativeRealFft final : public RealFft {
public:
    explicit NativeRealFft(std::size_t n) : RealFft(n), half_(n / 2), z_(n / 2), wr_(n / 2 + 1), wi_(n / 2 + 1) {
        if (!isPowerOfTwo(n) || n < 4) throw std::invalid_argument("native real FFT requires a power-of-two size >= 4");
        for (std::size_t k = 0; k <= n / 2; ++k) {
            const double a = -kTwoPi * static_cast<double>(k) / static_cast<double>(n);
            wr_[k] = std::cos(a);
            wi_[k] = std::sin(a);
        }
    }

    void forward(const double* in, Complex* out) override {
        const std::size_t m = n_ / 2;
        for (std::size_t i = 0; i < m; ++i) z_[i] = Complex(in[2 * i], in[2 * i + 1]);
        half_.forward(z_.data(), z_.data());
        for (std::size_t k = 0; k <= m; ++k) {
            const Complex zk = z_[k == m ? 0 : k];
            const Complex zc = std::conj(z_[(m - k) % m]);
            // E = (Zk + conj(Z[M-k]))/2 ; O = (Zk - conj(Z[M-k]))/(2j)
            const double er = 0.5 * (zk.real() + zc.real());
            const double ei = 0.5 * (zk.imag() + zc.imag());
            const double orr = 0.5 * (zk.imag() - zc.imag());
            const double oi = -0.5 * (zk.real() - zc.real());
            out[k] = Complex(er + wr_[k] * orr - wi_[k] * oi, ei + wr_[k] * oi + wi_[k] * orr);
        }
    }

    void inverse(const Complex* in, double* out) override {
        const std::size_t m = n_ / 2;
        for (std::size_t k = 0; k < m; ++k) {
            Complex xk = in[k];
            Complex xc = std::conj(in[m - k]);
            if (k == 0) {
                xk = Complex(in[0].real(), 0.0);
                xc = Complex(in[m].real(), 0.0);
            }
            const double er = 0.5 * (xk.real() + xc.real());
            const double ei = 0.5 * (xk.imag() + xc.imag());
            // O = (Xk - conj(X[M-k])) / (2 W^k), 1/W^k = conj(W^k)
            const double dr = 0.5 * (xk.real() - xc.real());
            const double di = 0.5 * (xk.imag() - xc.imag());
            const double orr = dr * wr_[k] + di * wi_[k];
            const double oi = di * wr_[k] - dr * wi_[k];
            // Z = E + j*O
            z_[k] = Complex(er - oi, ei + orr);
        }
        half_.inverse(z_.data(), z_.data());
        for (std::size_t i = 0; i < m; ++i) {
            out[2 * i] = z_[i].real();
            out[2 * i + 1] = z_[i].imag();
        }
    }

private:
    NativeComplexFft half_;
    std::vector<Complex> z_;
    std::vector<double> wr_, wi_;
};

class NativeBackend final : public FftBackend {
public:
    std::string_view name() const noexcept override { return "native"; }
    bool supportsSize(std::size_t n) const noexcept override { return isPowerOfTwo(n) && n >= 4; }
    std::unique_ptr<RealFft> createReal(std::size_t n) const override { return std::make_unique<NativeRealFft>(n); }
    std::unique_ptr<ComplexFft> createComplex(std::size_t n) const override {
        return std::make_unique<NativeComplexFft>(n);
    }
};

// ---------------------------------------------------------------------------------------------
// KissFFT (double precision build)
// ---------------------------------------------------------------------------------------------
class KissRealFft final : public RealFft {
public:
    explicit KissRealFft(std::size_t n) : RealFft(n) {
        if (n < 2 || (n & 1u)) throw std::invalid_argument("kissfft real FFT requires an even size");
        fwd_ = kiss_fftr_alloc(static_cast<int>(n), 0, nullptr, nullptr);
        inv_ = kiss_fftr_alloc(static_cast<int>(n), 1, nullptr, nullptr);
        if (!fwd_ || !inv_) throw std::bad_alloc();
    }
    ~KissRealFft() override {
        kiss_fftr_free(fwd_);
        kiss_fftr_free(inv_);
    }
    void forward(const double* in, Complex* out) override {
        kiss_fftr(fwd_, in, reinterpret_cast<kiss_fft_cpx*>(out));
    }
    void inverse(const Complex* in, double* out) override {
        kiss_fftri(inv_, reinterpret_cast<const kiss_fft_cpx*>(in), out);
        const double s = 1.0 / static_cast<double>(n_);
        for (std::size_t i = 0; i < n_; ++i) out[i] *= s;
    }

private:
    kiss_fftr_cfg fwd_ = nullptr;
    kiss_fftr_cfg inv_ = nullptr;
};

class KissComplexFft final : public ComplexFft {
public:
    explicit KissComplexFft(std::size_t n) : ComplexFft(n), scratch_(n) {
        fwd_ = kiss_fft_alloc(static_cast<int>(n), 0, nullptr, nullptr);
        inv_ = kiss_fft_alloc(static_cast<int>(n), 1, nullptr, nullptr);
        if (!fwd_ || !inv_) throw std::bad_alloc();
    }
    ~KissComplexFft() override {
        kiss_fft_free(fwd_);
        kiss_fft_free(inv_);
    }
    void forward(const Complex* in, Complex* out) override { run(fwd_, in, out, 1.0); }
    void inverse(const Complex* in, Complex* out) override { run(inv_, in, out, 1.0 / static_cast<double>(n_)); }

private:
    void run(kiss_fft_cfg cfg, const Complex* in, Complex* out, double scale) {
        // kiss_fft would malloc a temporary for in-place calls; use our own scratch instead.
        Complex* dst = (in == out) ? scratch_.data() : out;
        kiss_fft(cfg, reinterpret_cast<const kiss_fft_cpx*>(in), reinterpret_cast<kiss_fft_cpx*>(dst));
        if (scale != 1.0)
            for (std::size_t i = 0; i < n_; ++i) dst[i] *= scale;
        if (dst != out) std::memcpy(static_cast<void*>(out), dst, n_ * sizeof(Complex));
    }
    kiss_fft_cfg fwd_ = nullptr;
    kiss_fft_cfg inv_ = nullptr;
    std::vector<Complex> scratch_;
};

class KissBackend final : public FftBackend {
public:
    std::string_view name() const noexcept override { return "kissfft"; }
    bool supportsSize(std::size_t n) const noexcept override { return n >= 2 && (n % 2) == 0; }
    std::unique_ptr<RealFft> createReal(std::size_t n) const override { return std::make_unique<KissRealFft>(n); }
    std::unique_ptr<ComplexFft> createComplex(std::size_t n) const override {
        return std::make_unique<KissComplexFft>(n);
    }
};

const KissBackend kKiss;
const NativeBackend kNative;
const FftBackend* const kBackends[] = {&kKiss, &kNative};
std::atomic<const FftBackend*> gDefault{&kKiss};

}  // namespace

std::span<const FftBackend* const> fftBackends() { return kBackends; }

const FftBackend* findFftBackend(std::string_view name) {
    for (const FftBackend* b : kBackends)
        if (b->name() == name) return b;
    return nullptr;
}

const FftBackend& defaultFftBackend() { return *gDefault.load(std::memory_order_acquire); }

bool setDefaultFftBackend(std::string_view name) {
    const FftBackend* b = findFftBackend(name);
    if (!b) return false;
    gDefault.store(b, std::memory_order_release);
    return true;
}

std::unique_ptr<RealFft> makeRealFft(std::size_t n) {
    const FftBackend& b = defaultFftBackend();
    if (!b.supportsSize(n)) throw std::invalid_argument("FFT size " + std::to_string(n) + " not supported by backend");
    return b.createReal(n);
}

std::unique_ptr<ComplexFft> makeComplexFft(std::size_t n) {
    const FftBackend& b = defaultFftBackend();
    if (!b.supportsSize(n)) throw std::invalid_argument("FFT size " + std::to_string(n) + " not supported by backend");
    return b.createComplex(n);
}

}  // namespace aether::dsp
