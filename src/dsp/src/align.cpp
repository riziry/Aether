// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/align.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace aether::dsp {

std::vector<Complex> responseOnGrid(const SourceResponse& s, std::span<const double> grid) {
    std::vector<Complex> out(grid.size(), Complex{});
    const std::size_t n = std::min({s.freq.size(), s.magnitudeDb.size(), s.phaseDeg.size()});
    if (n == 0) return out;
    const double gain = dbToAmplitude(s.offsetGainDb) * (s.invert ? -1.0 : 1.0);
    const double delaySeconds = (s.captureDelayMs + s.offsetDelayMs) * 1e-3;
    for (std::size_t g = 0; g < grid.size(); ++g) {
        const double f = grid[g];
        if (!(f >= s.freq[0] && f <= s.freq[n - 1])) continue;
        auto it = std::lower_bound(s.freq.begin(), s.freq.begin() + static_cast<std::ptrdiff_t>(n), f);
        std::size_t i = static_cast<std::size_t>(it - s.freq.begin());
        double magDb, phase;
        if (i < n && s.freq[i] == f) {
            magDb = s.magnitudeDb[i];
            phase = degToRad(s.phaseDeg[i]);
        } else {
            if (i == 0) i = 1;
            const double f0 = s.freq[i - 1], f1 = s.freq[i];
            const double t = (f0 > 0.0 && f1 > f0) ? std::log(f / f0) / std::log(f1 / f0) : 0.0;
            magDb = s.magnitudeDb[i - 1] + t * (s.magnitudeDb[i] - s.magnitudeDb[i - 1]);
            const double p0 = degToRad(s.phaseDeg[i - 1]);
            const double dp = wrapPhase(degToRad(s.phaseDeg[i]) - p0);  // shortest way round between neighbours
            phase = p0 + t * dp;
        }
        out[g] = gain * std::polar(dbToAmplitude(magDb), phase - kTwoPi * f * delaySeconds);
    }
    return out;
}

AlignmentResult findAlignment(std::span<const double> grid, std::span<const Complex> a, std::span<const Complex> b, double fLo, double fHi,
                              double maxDelayMs, bool allowInvert) {
    AlignmentResult r;
    const std::size_t n = std::min({grid.size(), a.size(), b.size()});
    // Band points with octave-balanced weights (grids may be linear or logarithmic).
    std::vector<double> w, f;
    std::vector<Complex> c;
    double ideal = 0.0, louderA = 0.0, louderB = 0.0, base = 0.0;  // base = sum w (|A|^2 + |B|^2)
    for (std::size_t i = 0; i < n; ++i) {
        if (grid[i] < fLo || grid[i] > fHi || std::abs(a[i]) == 0.0 || std::abs(b[i]) == 0.0) continue;
        const double lo = i > 0 ? std::sqrt(grid[i - 1] * grid[i]) : grid[i];
        const double hi = i + 1 < n ? std::sqrt(grid[i] * grid[i + 1]) : grid[i];
        const double wi = std::max(1e-6, std::log2(std::max(hi, lo * (1 + 1e-9)) / std::max(lo, 1e-9)));
        w.push_back(wi);
        f.push_back(grid[i]);
        c.push_back(std::conj(a[i]) * b[i]);
        const double m = std::abs(a[i]) + std::abs(b[i]);
        ideal += wi * m * m;
        louderA += wi * std::norm(a[i]);
        louderB += wi * std::norm(b[i]);
        base += wi * (std::norm(a[i]) + std::norm(b[i]));
    }
    if (f.size() < 3 || ideal <= 0.0) {
        r.message = "the two traces do not overlap with signal in the chosen band";
        return r;
    }
    // E(tau, p) = base + 2 p S(tau), S(tau) = sum w Re(conj(A) B e^{-j w tau}) (B delayed by tau)
    auto cross = [&](double tauMs) {
        double s = 0.0;
        for (std::size_t k = 0; k < f.size(); ++k) s += w[k] * std::real(c[k] * std::polar(1.0, -kTwoPi * f[k] * tauMs * 1e-3));
        return s;
    };
    struct Cand {
        double tau, s;
    };
    std::vector<Cand> scan;
    const auto steps = static_cast<int>(std::lround(maxDelayMs / 0.01));
    for (int k = -steps; k <= steps; ++k) {
        const double tau = k * 0.01;
        scan.push_back({tau, cross(tau)});
    }
    auto score = [&](const Cand& x, bool inv) { return inv ? -x.s : x.s; };
    auto bestOf = [&](auto accept) {
        double bestScore = -1e300;
        Cand best{0, 0};
        bool inv = false;
        for (const auto& x : scan)
            for (int p = 0; p < (allowInvert ? 2 : 1); ++p) {
                if (!accept(x.tau)) continue;
                const double s = score(x, p == 1);
                if (s > bestScore) {
                    bestScore = s;
                    best = x;
                    inv = p == 1;
                }
            }
        return std::pair{best, inv};
    };
    auto [best, inv] = bestOf([](double) { return true; });
    // refine to 0.001 ms
    double tau = best.tau, s = score(best, inv);
    for (double t = best.tau - 0.01; t <= best.tau + 0.01; t += 0.001) {
        const double v = inv ? -cross(t) : cross(t);
        if (v > s) {
            s = v;
            tau = t;
        }
    }
    r.valid = true;
    r.delayMs = tau;
    r.invert = inv;
    r.efficiencyPercent = 100.0 * (base + 2.0 * s) / ideal;
    r.gainOverLouderDb = powerToDb((base + 2.0 * s) / std::max(louderA, louderB));
    // Alternative: best solution at least half a period of the band centre away.
    const double fc = std::sqrt(f.front() * f.back());
    const double halfPeriodMs = 500.0 / fc;
    auto [alt, altInv] = bestOf([&](double t) { return std::abs(t - tau) >= halfPeriodMs; });
    r.alternativeDelayMs = alt.tau;
    r.alternativeInvert = altInv;
    r.alternativeEfficiencyPercent = 100.0 * (base + 2.0 * score(alt, altInv)) / ideal;
    // Energy-weighted phase difference after alignment.
    Complex acc{};
    for (std::size_t k = 0; k < f.size(); ++k) acc += w[k] * (inv ? -1.0 : 1.0) * std::conj(c[k] * std::polar(1.0, -kTwoPi * f[k] * tau * 1e-3));
    r.phaseDifferenceDeg = radToDeg(std::arg(acc));
    return r;
}

double combinedCoherence(Complex a, Complex b, double coherenceA, double coherenceB, bool ratio) {
    const double ga = std::clamp(coherenceA, 1e-4, 1.0), gb = std::clamp(coherenceB, 1e-4, 1.0);
    const double na = (1.0 - ga) / ga, nb = (1.0 - gb) / gb;
    if (ratio) return 1.0 / (1.0 + na + nb);
    const double s = std::norm(a + b), noise = na * std::norm(a) + nb * std::norm(b);
    return s + noise > 0.0 ? s / (s + noise) : 0.0;
}

namespace {
// Reference curve at f: log-frequency interpolation of the unwrapped values; NaN outside it or next to a gap.
double referenceAt(const PhaseCurve& ref, double f) {
    const std::size_t n = std::min(ref.freq.size(), ref.deg.size());
    if (n == 0 || !(f >= ref.freq[0] && f <= ref.freq[n - 1])) return std::numeric_limits<double>::quiet_NaN();
    auto it = std::lower_bound(ref.freq.begin(), ref.freq.begin() + static_cast<std::ptrdiff_t>(n), f);
    std::size_t i = static_cast<std::size_t>(it - ref.freq.begin());
    if (i < n && ref.freq[i] == f) return ref.deg[i];
    if (i == 0) i = 1;
    const double f0 = ref.freq[i - 1], f1 = ref.freq[i];
    const double t = (f0 > 0.0 && f1 > f0) ? std::log(f / f0) / std::log(f1 / f0) : 0.0;
    return ref.deg[i - 1] + t * (ref.deg[i] - ref.deg[i - 1]);  // NaN propagates from either neighbour
}
}  // namespace

std::vector<double> unwrapForDisplay(std::span<const double> freq, std::span<const double> wrappedDeg, const std::vector<bool>& valid,
                                     double anchorHz, const PhaseCurve* reference) {
    const std::size_t n = std::min({freq.size(), wrappedDeg.size(), valid.size()});
    std::vector<double> out(freq.size(), std::numeric_limits<double>::quiet_NaN());
    bool any = false;
    double prev = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        if (!valid[i] || !std::isfinite(wrappedDeg[i])) continue;
        const double p = degToRad(wrappedDeg[i]);
        prev = any ? prev + wrapPhase(p - prev) : p;  // the branch of p nearest the previous shown point
        out[i] = prev;
        any = true;
    }
    if (!any) return out;
    for (auto& v : out)
        if (std::isfinite(v)) v = radToDeg(v);
    double shiftTurns = 0.0;
    bool shifted = false;
    if (reference) {
        double sw = 0.0, swd = 0.0;
        int common = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(out[i]) || !(freq[i] > 0.0)) continue;
            const double r = referenceAt(*reference, freq[i]);
            if (!std::isfinite(r)) continue;
            const double lo = i > 0 && freq[i - 1] > 0.0 ? std::sqrt(freq[i - 1] * freq[i]) : freq[i];
            const double hi = i + 1 < n ? std::sqrt(freq[i] * freq[i + 1]) : freq[i];
            const double w = std::max(1e-6, std::log2(std::max(hi, lo * (1 + 1e-9)) / lo));  // per-octave balance
            sw += w;
            swd += w * (r - out[i]);
            ++common;
        }
        if (common >= 3 && sw > 0.0) {
            shiftTurns = std::round(swd / sw / 360.0);
            shifted = true;
        }
    }
    if (!shifted) {
        std::size_t k = n;
        double best = 1e300;
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(out[i]) || !(freq[i] > 0.0)) continue;
            const double d = std::abs(std::log(freq[i] / anchorHz));
            if (d < best) {
                best = d;
                k = i;
            }
        }
        if (k == n)  // only a 0 Hz point is shown
            for (std::size_t i = 0; i < n && k == n; ++i)
                if (std::isfinite(out[i])) k = i;
        shiftTurns = std::round((radToDeg(wrapPhase(degToRad(out[k]))) - out[k]) / 360.0);
    }
    for (auto& v : out)
        if (std::isfinite(v)) v += 360.0 * shiftTurns;
    return out;
}

}  // namespace aether::dsp
