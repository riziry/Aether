// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "aether/dsp/types.hpp"

#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace aether::dsp {

// Real-input FFT plan. Plans own scratch memory and are NOT safe for concurrent use;
// create one plan per thread / engine. Plan creation allocates, transforms never do.
class RealFft {
public:
    virtual ~RealFft() = default;
    RealFft(const RealFft&) = delete;
    RealFft& operator=(const RealFft&) = delete;

    [[nodiscard]] std::size_t size() const noexcept { return n_; }
    [[nodiscard]] std::size_t bins() const noexcept { return n_ / 2 + 1; }

    // X[k] = sum_n x[n] * exp(-j*2*pi*k*n/N), k = 0..N/2. Unnormalised.
    virtual void forward(const double* in, Complex* out) = 0;
    // x[n] = (1/N) * sum_k X[k] * exp(+j*2*pi*k*n/N) over the full Hermitian spectrum. Normalised,
    // so inverse(forward(x)) == x. The imaginary parts of X[0] and X[N/2] are ignored.
    virtual void inverse(const Complex* in, double* out) = 0;

    void forward(std::span<const double> in, std::span<Complex> out);
    void inverse(std::span<const Complex> in, std::span<double> out);

protected:
    explicit RealFft(std::size_t n) : n_(n) {}
    std::size_t n_;
};

// Complex FFT plan (same conventions: forward unnormalised, inverse normalised by 1/N).
class ComplexFft {
public:
    virtual ~ComplexFft() = default;
    ComplexFft(const ComplexFft&) = delete;
    ComplexFft& operator=(const ComplexFft&) = delete;

    [[nodiscard]] std::size_t size() const noexcept { return n_; }
    virtual void forward(const Complex* in, Complex* out) = 0;
    virtual void inverse(const Complex* in, Complex* out) = 0;

protected:
    explicit ComplexFft(std::size_t n) : n_(n) {}
    std::size_t n_;
};

// Replaceable FFT implementation. AETHER ships two:
//   "kissfft" - KissFFT 131.x compiled in double precision (default, BSD-3-Clause)
//   "native"  - built-in radix-2 reference implementation (power-of-two sizes only)
class FftBackend {
public:
    virtual ~FftBackend() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual bool supportsSize(std::size_t n) const noexcept = 0;
    [[nodiscard]] virtual std::unique_ptr<RealFft> createReal(std::size_t n) const = 0;
    [[nodiscard]] virtual std::unique_ptr<ComplexFft> createComplex(std::size_t n) const = 0;
};

[[nodiscard]] std::span<const FftBackend* const> fftBackends();
[[nodiscard]] const FftBackend* findFftBackend(std::string_view name);
[[nodiscard]] const FftBackend& defaultFftBackend();
// Selects the process-wide default backend used by makeRealFft/makeComplexFft. Returns false if unknown.
bool setDefaultFftBackend(std::string_view name);

[[nodiscard]] std::unique_ptr<RealFft> makeRealFft(std::size_t n);
[[nodiscard]] std::unique_ptr<ComplexFft> makeComplexFft(std::size_t n);

[[nodiscard]] constexpr bool isPowerOfTwo(std::size_t n) noexcept { return n != 0 && (n & (n - 1)) == 0; }
[[nodiscard]] constexpr std::size_t nextPowerOfTwo(std::size_t n) noexcept {
    std::size_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

// FFT sizes offered for real-time analysis and for impulse-response work.
inline constexpr std::size_t kRealtimeFftSizes[] = {128, 256, 512, 1024, 2048, 4096, 8192,
                                                    16384, 32768, 65536, 131072};
inline constexpr std::size_t kMaxIrFftSize = 524288;  // 512K

}  // namespace aether::dsp
