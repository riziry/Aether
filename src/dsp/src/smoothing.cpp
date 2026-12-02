// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/smoothing.hpp"

#include <algorithm>
#include <stdexcept>

namespace aether::dsp {

void FractionalOctaveSmoother::configure(std::span<const double> f, double fraction) {
    fraction_ = fraction;
    const std::size_t n = f.size();
    cellLo_.resize(n);
    cellHi_.resize(n);
    lo_.resize(n);
    hi_.resize(n);
    first_.resize(n);
    last_.resize(n);
    if (n == 0) return;
    for (std::size_t i = 0; i < n; ++i) {
        cellLo_[i] = i == 0 ? std::max(0.0, f[0] - (n > 1 ? (f[1] - f[0]) / 2.0 : 0.5)) : (f[i - 1] + f[i]) / 2.0;
        cellHi_[i] = i + 1 == n ? f[i] + (n > 1 ? (f[i] - f[i - 1]) / 2.0 : 0.5) : (f[i] + f[i + 1]) / 2.0;
    }
    if (fraction <= 0.0) return;
    const double k = std::pow(2.0, 1.0 / (2.0 * fraction));
    std::size_t a = 0, b = 0;
    for (std::size_t i = 0; i < n; ++i) {
        // Never narrower than the point's own cell.
        lo_[i] = std::min(f[i] / k, cellLo_[i]);
        hi_[i] = std::max(f[i] * k, cellHi_[i]);
        while (a < n && cellHi_[a] <= lo_[i]) ++a;
        if (b < a) b = a;
        while (b + 1 < n && cellLo_[b + 1] < hi_[i]) ++b;
        first_[i] = std::min(a, i);
        last_[i] = std::max(b, i);
    }
}

template <class T>
void FractionalOctaveSmoother::run(std::span<const T> in, std::span<T> out) const {
    const std::size_t n = lo_.size();
    if (in.size() < n || out.size() < n) throw std::invalid_argument("smoother: size mismatch");
    if (fraction_ <= 0.0) {
        std::copy_n(in.begin(), n, out.begin());
        return;
    }
    // Prefix integral over contiguous cells: P[j] = sum_{m<j} v_m * width_m.  O(n) overall.
    std::vector<T> prefix(n + 1);
    prefix[0] = T{};
    for (std::size_t j = 0; j < n; ++j) prefix[j + 1] = prefix[j] + in[j] * (cellHi_[j] - cellLo_[j]);
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t a = first_[i];
        const std::size_t b = last_[i];
        const double lo = std::max(lo_[i], cellLo_[a]);
        const double hi = std::min(hi_[i], cellHi_[b]);
        if (hi <= lo) {
            out[i] = in[i];
            continue;
        }
        T acc;
        if (a == b) {
            acc = in[a] * (hi - lo);
        } else {
            acc = in[a] * (cellHi_[a] - lo) + (prefix[b] - prefix[a + 1]) + in[b] * (hi - cellLo_[b]);
        }
        out[i] = acc / (hi - lo);
    }
}

void FractionalOctaveSmoother::apply(std::span<const double> in, std::span<double> out) const { run(in, out); }
void FractionalOctaveSmoother::apply(std::span<const Complex> in, std::span<Complex> out) const { run(in, out); }

}  // namespace aether::dsp
