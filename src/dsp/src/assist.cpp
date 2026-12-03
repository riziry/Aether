// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/assist.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace aether::dsp {

std::string noteName(double frequencyHz) {
    if (!(frequencyHz > 0.0)) return {};
    static constexpr std::array<const char*, 12> kNames{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const double midi = 69.0 + 12.0 * std::log2(frequencyHz / 440.0);
    const long n = std::lround(midi);
    const int cents = static_cast<int>(std::lround(100.0 * (midi - static_cast<double>(n))));
    const long octave = static_cast<long>(std::floor(static_cast<double>(n) / 12.0)) - 1;
    const auto idx = static_cast<std::size_t>(((n % 12) + 12) % 12);
    return std::format("{}{} {:+d} c", kNames[idx], octave, cents);
}

std::vector<RingCandidate> findRingingPeaks(std::span<const double> freq, std::span<const float> levelDb, double minProminenceDb,
                                            std::size_t maxCount, double fLo, double fHi) {
    const std::size_t n = std::min(freq.size(), levelDb.size());
    std::vector<RingCandidate> found;
    if (n < 8) return found;
    // Prefix sums of the level for O(1) local means.
    std::vector<double> pre(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) pre[i + 1] = pre[i] + static_cast<double>(levelDb[i]);
    auto sum = [&](std::size_t a, std::size_t b) { return pre[b] - pre[a]; };  // [a, b)
    constexpr std::size_t kGuard = 3;                    // bins around the peak left out of the reference
    const double third = std::pow(2.0, 1.0 / 3.0);
    for (std::size_t i = 1; i + 1 < n; ++i) {
        const double f = freq[i];
        if (f < fLo || f > fHi) continue;
        const float v = levelDb[i];
        if (!(v >= levelDb[i - 1] && v > levelDb[i + 1])) continue;
        // Reference: mean level within +-1/3 octave, the peak's own +-3 bins left out.
        const auto lo = static_cast<std::size_t>(std::lower_bound(freq.begin(), freq.begin() + static_cast<std::ptrdiff_t>(n), f / third) - freq.begin());
        const auto hi = static_cast<std::size_t>(std::upper_bound(freq.begin(), freq.begin() + static_cast<std::ptrdiff_t>(n), f * third) - freq.begin());
        const std::size_t g0 = i > kGuard ? i - kGuard : 0, g1 = std::min(n, i + kGuard + 1);
        double s = 0.0;
        std::size_t count = 0;
        if (g0 > lo) {
            s += sum(lo, g0);
            count += g0 - lo;
        }
        if (hi > g1) {
            s += sum(g1, hi);
            count += hi - g1;
        }
        if (count < 4) continue;
        const double prominence = static_cast<double>(v) - s / static_cast<double>(count);
        if (prominence < minProminenceDb) continue;
        // Parabolic interpolation of the peak position on the dB values.
        const double a = levelDb[i - 1], b = v, c = levelDb[i + 1];
        const double den = a - 2.0 * b + c;
        const double p = den != 0.0 ? std::clamp(0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
        const double df = p >= 0.0 ? freq[i + 1] - f : f - freq[i - 1];
        RingCandidate rc;
        rc.frequencyHz = f + p * df;
        rc.levelDb = v;
        rc.prominenceDb = prominence;
        found.push_back(rc);
    }
    std::sort(found.begin(), found.end(), [](const auto& x, const auto& y) { return x.prominenceDb > y.prominenceDb; });
    std::vector<RingCandidate> out;
    const double twelfth = std::pow(2.0, 1.0 / 12.0);
    for (auto& c : found) {
        bool close = false;
        for (const auto& o : out)
            if (c.frequencyHz < o.frequencyHz * twelfth && c.frequencyHz > o.frequencyHz / twelfth) close = true;
        if (close) continue;
        c.note = noteName(c.frequencyHz);
        out.push_back(c);
        if (out.size() >= maxCount) break;
    }
    return out;
}

double peakingResponseDb(double f, double centreHz, double gainDb, double q) {
    if (!(f > 0.0) || !(centreHz > 0.0) || !(q > 0.0) || gainDb == 0.0) return 0.0;
    const double a = std::pow(10.0, gainDb / 40.0);
    const double x = f / centreHz;
    const double d = 1.0 - x * x;
    const double num = d * d + (x * a / q) * (x * a / q);
    const double den = d * d + (x / (a * q)) * (x / (a * q));
    return 10.0 * std::log10(num / den);
}

EqSuggestion suggestEq(std::span<const double> freq, std::span<const double> deviationDb, const EqOptions& o) {
    EqSuggestion s;
    const std::size_t n = std::min(freq.size(), deviationDb.size());
    s.correctionDb.assign(freq.size(), 0.0);
    // Points in the band, with per-octave weights (linear and log grids count every octave equally).
    std::vector<std::size_t> idx;
    for (std::size_t i = 0; i < n; ++i)
        if (freq[i] >= o.fLo && freq[i] <= o.fHi && std::isfinite(deviationDb[i])) idx.push_back(i);
    if (idx.size() < 3) return s;
    const std::size_t m = idx.size();
    std::vector<double> f(m), r(m), w(m);
    for (std::size_t k = 0; k < m; ++k) {
        f[k] = freq[idx[k]];
        r[k] = deviationDb[idx[k]];
    }
    for (std::size_t k = 0; k < m; ++k) {
        const double lo = k > 0 ? std::sqrt(f[k - 1] * f[k]) : f[k];
        const double hi = k + 1 < m ? std::sqrt(f[k] * f[k + 1]) : f[k];
        w[k] = std::max(1e-6, std::log2(std::max(hi, lo * (1 + 1e-9)) / lo));
    }
    auto rms = [&](const std::vector<double>& v) {
        double a = 0.0, ws = 0.0;
        for (std::size_t k = 0; k < m; ++k) {
            a += w[k] * v[k] * v[k];
            ws += w[k];
        }
        return std::sqrt(a / ws);
    };
    s.rmsBeforeDb = rms(r);
    std::vector<bool> masked(m, false);  // narrow dips left alone
    // Coordinate search of centre (1/24-octave steps), Q and gain on small multiplicative grids.
    // A boost centred within half an octave of a cancellation is never proposed: the cancellation's own points are
    // left out of the error, so a broad boost on top of it would look free while only wasting headroom there.
    auto nearSkipped = [&](double fc) {
        for (double d : s.skippedDipsHz)
            if (fc > d / std::sqrt(2.0) && fc < d * std::sqrt(2.0)) return true;
        return false;
    };
    auto allowed = [&](const EqBand& c) { return !(c.gainDb > 0.0 && nearSkipped(c.frequencyHz)); };
    auto refine = [&](EqBand& b, const auto& cost, int passes) {
        for (int pass = 0; pass < passes; ++pass)
            for (double fm : {std::pow(2.0, -1.0 / 24.0), 1.0, std::pow(2.0, 1.0 / 24.0)})
                for (double qm : {0.8, 0.9, 1.0, 1.12, 1.25})
                    for (double gm : {0.85, 0.95, 1.0, 1.05, 1.15}) {
                        EqBand c{b.frequencyHz * fm, std::clamp(b.gainDb * gm, -o.maxCutDb, o.maxBoostDb), std::clamp(b.q * qm, o.minQ, o.maxQ)};
                        if (allowed(c) && cost(c) < cost(b)) b = c;
                    }
    };
    auto qFromWidth = [&](double oct) {
        const double b = std::pow(2.0, std::max(oct, 0.05));
        return std::clamp(std::sqrt(b) / (b - 1.0), o.minQ, o.maxQ);
    };
    for (int guard = 0; static_cast<int>(s.bands.size()) < o.maxBands && guard < 4 * o.maxBands; ++guard) {
        std::size_t k0 = m;
        for (std::size_t k = 0; k < m; ++k)
            if (!masked[k] && (k0 == m || std::abs(r[k]) > std::abs(r[k0]))) k0 = k;
        if (k0 == m || std::abs(r[k0]) < o.stopDb) break;
        const double peak = r[k0];
        // Width where the deviation falls to half of the peak (same sign), in octaves.
        auto edge = [&](int dir) {
            for (long k = static_cast<long>(k0) + dir; k >= 0 && k < static_cast<long>(m); k += dir) {
                const auto kk = static_cast<std::size_t>(k);
                if (r[kk] * peak <= 0.5 * peak * peak) {  // r/peak <= 0.5
                    const auto prev = static_cast<std::size_t>(k - dir);
                    const double t = (r[prev] - 0.5 * peak) / (r[prev] - r[kk]);
                    return std::exp(std::log(f[prev]) + t * (std::log(f[kk]) - std::log(f[prev])));
                }
            }
            return -1.0;
        };
        double fL = edge(-1), fR = edge(+1);
        if (fL < 0 && fR < 0) {
            fL = f.front();
            fR = f.back();
        } else if (fL < 0) {
            fL = f[k0] * f[k0] / fR;
        } else if (fR < 0) {
            fR = f[k0] * f[k0] / fL;
        }
        const double widthOct = std::log2(fR / fL);
        const bool partOfCancellation = peak < 0.0 && nearSkipped(f[k0]);
        if (peak < 0.0 && (widthOct < o.minBoostWidthOct || partOfCancellation)) {
            // A narrow dip: almost always a cancellation (reflection, interference). Boosting it wastes headroom.
            // Left alone out to where it has faded below the stop threshold, shoulders included.
            if (!partOfCancellation) s.skippedDipsHz.push_back(f[k0]);
            std::size_t a = k0, z = k0;
            while (a > 0 && r[a - 1] < -o.stopDb) --a;
            while (z + 1 < m && r[z + 1] < -o.stopDb) ++z;
            for (std::size_t k = a; k <= z; ++k) masked[k] = true;
            continue;
        }
        EqBand b;
        b.frequencyHz = std::sqrt(fL * fR);
        b.gainDb = std::clamp(-peak, -o.maxCutDb, o.maxBoostDb);
        b.q = qFromWidth(widthOct);
        // Local refinement: centre, Q and gain on small grids, against the residual within +-2 octaves of the
        // problem. The window is fixed: scoring each candidate around its own centre would let a band drift away
        // from the error it is meant to fix, because leaving it outside the window looks like an improvement.
        const double winLo = f[k0] / 4.0, winHi = f[k0] * 4.0;
        auto cost = [&](const EqBand& c) {
            double e = 0.0;
            for (std::size_t k = 0; k < m; ++k) {
                if (masked[k] || f[k] < winLo || f[k] > winHi) continue;
                const double d = r[k] + peakingResponseDb(f[k], c.frequencyHz, c.gainDb, c.q);
                e += w[k] * d * d;
            }
            return e;
        };
        refine(b, cost, 3);
        if (std::abs(b.gainDb) < 0.25) {
            for (std::size_t k = 0; k < m; ++k)
                if (f[k] >= fL && f[k] <= fR) masked[k] = true;  // nothing worth doing here
            continue;
        }
        for (std::size_t k = 0; k < m; ++k) r[k] += peakingResponseDb(f[k], b.frequencyHz, b.gainDb, b.q);
        s.bands.push_back(b);
    }
    // Joint tidy-up: each band is re-fitted against what the others leave; same-direction bands closer than 1/6
    // octave become one (one problem, one band); bands under 0.5 dB are dropped.
    auto apply = [&](const EqBand& b, double sign) {
        for (std::size_t k = 0; k < m; ++k) r[k] += sign * peakingResponseDb(f[k], b.frequencyHz, b.gainDb, b.q);
    };
    auto jointPass = [&](int passes) {
    for (int pass = 0; pass < passes; ++pass)
        for (auto& b : s.bands) {
            for (std::size_t k = 0; k < m; ++k) r[k] -= peakingResponseDb(f[k], b.frequencyHz, b.gainDb, b.q);
            const double winLo = b.frequencyHz / 4.0, winHi = b.frequencyHz * 4.0;
            auto cost = [&](const EqBand& c) {
                double e = 0.0;
                for (std::size_t k = 0; k < m; ++k) {
                    if (masked[k] || f[k] < winLo || f[k] > winHi) continue;
                    const double d = r[k] + peakingResponseDb(f[k], c.frequencyHz, c.gainDb, c.q);
                    e += w[k] * d * d;
                }
                return e;
            };
            refine(b, cost, 2);
            for (std::size_t k = 0; k < m; ++k) r[k] += peakingResponseDb(f[k], b.frequencyHz, b.gainDb, b.q);
        }
    };
    jointPass(3);
    for (bool merged = true; merged;) {
        merged = false;
        for (std::size_t i = 0; i < s.bands.size() && !merged; ++i)
            for (std::size_t j = i + 1; j < s.bands.size() && !merged; ++j) {
                const auto& a = s.bands[i];
                const auto& b = s.bands[j];
                if (a.gainDb * b.gainDb <= 0.0 || std::abs(std::log2(a.frequencyHz / b.frequencyHz)) > 1.0 / 6.0) continue;
                const double wa = std::abs(a.gainDb), wb = std::abs(b.gainDb);
                EqBand one{std::exp((wa * std::log(a.frequencyHz) + wb * std::log(b.frequencyHz)) / (wa + wb)),
                           std::clamp(a.gainDb + b.gainDb, -o.maxCutDb, o.maxBoostDb), wa >= wb ? a.q : b.q};
                apply(a, -1.0);
                apply(b, -1.0);
                apply(one, 1.0);
                s.bands.erase(s.bands.begin() + static_cast<std::ptrdiff_t>(j));
                s.bands[i] = one;
                merged = true;
            }
        if (merged) jointPass(3);
    }
    for (auto it = s.bands.begin(); it != s.bands.end();) {
        if (std::abs(it->gainDb) >= 0.5) {
            ++it;
            continue;
        }
        for (std::size_t k = 0; k < m; ++k) r[k] -= peakingResponseDb(f[k], it->frequencyHz, it->gainDb, it->q);
        it = s.bands.erase(it);
    }
    s.rmsAfterDb = rms(r);
    for (std::size_t i = 0; i < freq.size(); ++i)
        for (const auto& b : s.bands) s.correctionDb[i] += peakingResponseDb(freq[i], b.frequencyHz, b.gainDb, b.q);
    return s;
}

}  // namespace aether::dsp
