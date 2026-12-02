// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/dsp/ir.hpp"

#include "aether/dsp/biquad.hpp"
#include "aether/dsp/fft.hpp"
#include "aether/dsp/octave.hpp"
#include "aether/dsp/spectrum.hpp"
#include "aether/dsp/weighting.hpp"

#include <algorithm>
#include <numeric>

namespace aether::dsp {

namespace {

struct Envelope {
    std::vector<double> t, db;
};

Envelope envelope(std::span<const double> e, std::size_t win, double fs) {
    Envelope r;
    const std::size_t blocks = e.size() / win;
    r.t.reserve(blocks);
    r.db.reserve(blocks);
    for (std::size_t b = 0; b < blocks; ++b) {
        double s = 0.0;
        for (std::size_t i = b * win; i < (b + 1) * win; ++i) s += e[i];
        r.t.push_back((static_cast<double>(b) + 0.5) * static_cast<double>(win) / fs);
        r.db.push_back(powerToDb(s / static_cast<double>(win)));
    }
    return r;
}

struct Line {
    double a = 0.0, b = 0.0, r = 0.0;
    bool ok = false;
};

Line regress(const std::vector<double>& t, const std::vector<double>& y, std::size_t i0, std::size_t i1) {
    Line l;
    i1 = std::min(i1, y.size());
    if (i1 <= i0 + 1) return l;
    const double n = static_cast<double>(i1 - i0);
    double mt = 0.0, my = 0.0;
    for (std::size_t i = i0; i < i1; ++i) {
        mt += t[i];
        my += y[i];
    }
    mt /= n;
    my /= n;
    double sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (std::size_t i = i0; i < i1; ++i) {
        const double dt = t[i] - mt, dy = y[i] - my;
        sxx += dt * dt;
        sxy += dt * dy;
        syy += dy * dy;
    }
    if (sxx <= 0.0) return l;
    l.b = sxy / sxx;
    l.a = my - l.b * mt;
    l.r = (syy > 0.0) ? sxy / std::sqrt(sxx * syy) : 0.0;
    l.ok = true;
    return l;
}

double meanRange(std::span<const double> e, std::size_t a, std::size_t b) {
    if (b <= a) return 0.0;
    double s = 0.0;
    for (std::size_t i = a; i < b; ++i) s += e[i];
    return s / static_cast<double>(b - a);
}

std::size_t argmax(const std::vector<double>& v) {
    return static_cast<std::size_t>(std::distance(v.begin(), std::max_element(v.begin(), v.end())));
}

// Squared, energy-ratio and decay analysis of one band.
BandParameters analyzeBand(std::span<const double> decayIr, std::span<const double> energyIr, std::size_t margin,
                           double fs, const IrAnalysisConfig& cfg, std::string label, double center) {
    BandParameters p;
    p.label = std::move(label);
    p.center = center;

    // --- decay parameters (Schroeder integration with Lundeby truncation/compensation)
    std::vector<double> e(decayIr.size());
    for (std::size_t i = 0; i < e.size(); ++i) e[i] = decayIr[i] * decayIr[i];
    const LundebyResult L = lundeby(e, fs);
    p.lundebyConverged = L.converged;
    p.inrDb = L.dynamicRangeDb;
    p.noiseFloorDb = -L.dynamicRangeDb;
    p.truncationSeconds = static_cast<double>(L.truncation) / fs;
    const auto edc = schroederDb(e, L.truncation, L.compensation);
    p.edt = fitDecay(edc, fs, 0.0, -10.0);
    p.t20 = fitDecay(edc, fs, -5.0, -25.0);
    p.t30 = fitDecay(edc, fs, -5.0, -35.0);
    p.edtRangeOk = p.inrDb >= 20.0;
    p.t20RangeOk = p.inrDb >= 35.0;
    p.t30RangeOk = p.inrDb >= 45.0;
    if (p.t30.valid && p.t30RangeOk) {
        p.rt = p.t30.seconds;
        p.rtSource = "T30";
        p.rtRangeOk = true;
    } else if (p.t20.valid && p.t20RangeOk) {
        p.rt = p.t20.seconds;
        p.rtSource = "T20";
        p.rtRangeOk = true;
    } else if (p.t30.valid) {
        p.rt = p.t30.seconds;
        p.rtSource = "T30";
    } else if (p.t20.valid) {
        p.rt = p.t20.seconds;
        p.rtSource = "T20";
    }
    if (p.t20.valid && p.t30.valid) p.curvaturePercent = 100.0 * (p.t30.seconds / p.t20.seconds - 1.0);
    const std::size_t step = std::max<std::size_t>(1, edc.size() / 2000);
    p.edcStepSeconds = static_cast<double>(step) / fs;
    for (std::size_t i = 0; i < edc.size(); i += step) p.edcDb.push_back(static_cast<float>(edc[i]));

    // --- energy parameters from the zero-phase band signal (t = 0 at index `margin`)
    std::vector<double> e2(energyIr.size());
    for (std::size_t i = 0; i < e2.size(); ++i) e2[i] = energyIr[i] * energyIr[i];
    const LundebyResult L2 = lundeby(std::span<const double>(e2).subspan(std::min(margin, e2.size())), fs);
    const double noise = L2.noisePower;
    const std::size_t end = std::min(e2.size(), margin + L2.truncation);
    auto sumRange = [&](std::size_t a, std::size_t b) {
        a = std::min(a, end);
        b = std::min(b, end);
        double s = 0.0;
        for (std::size_t i = a; i < b; ++i) s += e2[i] - noise;
        return s;
    };
    const double total = sumRange(0, end) + L2.compensation;
    if (total > 0.0) {
        auto ratio = [&](double ms) {
            const std::size_t split = margin + static_cast<std::size_t>(std::llround(ms * 1e-3 * fs));
            const double early = std::max(sumRange(0, split), total * 1e-12);
            const double late = std::max(sumRange(split, end) + L2.compensation, total * 1e-12);
            return std::pair{early, late};
        };
        auto [e35, l35] = ratio(35.0);
        auto [e50, l50] = ratio(50.0);
        auto [e80, l80] = ratio(80.0);
        auto [ec, lc] = ratio(cfg.earlyLateSplitMs);
        p.c35 = powerToDb(e35 / l35);
        p.c50 = powerToDb(e50 / l50);
        p.c80 = powerToDb(e80 / l80);
        p.cte = powerToDb(ec / lc);
        p.d50 = e50 / (e50 + l50);
        double tm = 0.0, s = 0.0;
        for (std::size_t i = 0; i < end; ++i) {
            const double v = e2[i] - noise;
            tm += v * (static_cast<double>(i) - static_cast<double>(margin)) / fs;
            s += v;
        }
        if (s > 0.0) p.tsMs = 1000.0 * tm / s;
    }
    return p;
}

}  // namespace

std::size_t findOnset(std::span<const double> ir, double thresholdDb) {
    double peak = 0.0;
    for (double v : ir) peak = std::max(peak, v * v);
    if (peak <= 0.0) return 0;
    const double th = peak * dbToPower(thresholdDb);
    for (std::size_t i = 0; i < ir.size(); ++i)
        if (ir[i] * ir[i] >= th) return i;
    return 0;
}

LundebyResult lundeby(std::span<const double> e, double fs) {
    LundebyResult res;
    const std::size_t n = e.size();
    res.truncation = n;
    if (n < 64 || fs <= 0.0) return res;
    const std::size_t tail = std::max<std::size_t>(n / 10, 1);
    double noise = meanRange(e, n - tail, n);
    res.noisePower = noise;

    std::size_t win = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(0.01 * fs)));
    Envelope env = envelope(e, win, fs);
    if (env.db.size() < 4) return res;
    std::size_t pk = argmax(env.db);
    double peakDb = env.db[pk];
    double noiseDb = powerToDb(noise);
    res.dynamicRangeDb = peakDb - noiseDb;
    if (peakDb - noiseDb < 10.0) return res;  // no usable decay above the noise

    std::size_t i1 = pk + 1;
    while (i1 < env.db.size() && env.db[i1] > noiseDb + 10.0) ++i1;
    Line line = regress(env.t, env.db, pk, std::max(i1, pk + 2));
    if (!line.ok || line.b >= 0.0) return res;
    const double maxT = static_cast<double>(n) / fs;
    double tc = std::clamp((noiseDb - line.a) / line.b, 0.0, maxT);

    for (int it = 0; it < 10; ++it) {
        res.iterations = it + 1;
        // 5 intervals per 10 dB of decay (Lundeby recommends 3..10).
        const double winSec = std::clamp(-10.0 / (line.b * 5.0), 0.0005, 0.05);
        win = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(winSec * fs)));
        env = envelope(e, win, fs);
        if (env.db.size() < 4) break;
        // Noise from 10 dB below the crosspoint, but always from at least the last 10% of the response.
        const double tn = tc - 10.0 / line.b;
        std::size_t ns = static_cast<std::size_t>(std::max(0.0, tn * fs));
        ns = std::min(ns, n - tail);
        noise = meanRange(e, ns, n);
        noiseDb = powerToDb(noise);
        pk = argmax(env.db);
        peakDb = env.db[pk];
        if (peakDb - noiseDb < 10.0) break;
        std::size_t a = pk;
        while (a < env.db.size() && env.db[a] > peakDb - 5.0) ++a;
        std::size_t b = a;
        while (b < env.db.size() && env.db[b] > noiseDb + 10.0) ++b;
        if (b < a + 3) {
            b = a;
            while (b < env.db.size() && env.db[b] > noiseDb + 5.0) ++b;
        }
        if (b < a + 2) break;
        const Line l2 = regress(env.t, env.db, a, b);
        if (!l2.ok || l2.b >= 0.0) break;
        line = l2;
        const double tcNew = std::clamp((noiseDb - line.a) / line.b, 0.0, maxT);
        const bool done = std::abs(tcNew - tc) < 0.001;
        tc = tcNew;
        if (done) {
            res.converged = true;
            break;
        }
    }
    res.truncation = std::clamp<std::size_t>(static_cast<std::size_t>(std::llround(tc * fs)), 1, n);
    res.noisePower = noise;
    res.slopeDbPerSecond = line.b;
    res.dynamicRangeDb = peakDb - noiseDb;
    const double r = std::pow(10.0, line.b / (10.0 * fs));  // per-sample decay factor of the modelled tail
    const double eTc = dbToPower(line.a + line.b * tc);
    res.compensation = (r < 1.0) ? eTc * r / (1.0 - r) : 0.0;
    return res;
}

std::vector<double> schroederDb(std::span<const double> e, std::size_t truncation, double compensation) {
    const std::size_t t = std::min(truncation, e.size());
    std::vector<double> edc(t);
    double acc = std::max(0.0, compensation);
    for (std::size_t i = t; i-- > 0;) {
        acc += e[i];
        edc[i] = acc;
    }
    if (t == 0 || edc[0] <= 0.0) return edc;
    const double ref = edc[0];
    for (double& v : edc) v = powerToDb(v / ref);
    return edc;
}

DecayFit fitDecay(std::span<const double> edc, double fs, double startDb, double endDb) {
    DecayFit f;
    f.startDb = startDb;
    f.endDb = endDb;
    std::size_t i0 = 0;
    while (i0 < edc.size() && edc[i0] > startDb) ++i0;
    if (i0 >= edc.size()) return f;
    std::size_t i1 = i0;
    while (i1 < edc.size() && edc[i1] > endDb) ++i1;
    if (i1 >= edc.size() || i1 < i0 + 2) return f;
    // Least squares on [i0, i1] with incremental sums.
    const double n = static_cast<double>(i1 - i0 + 1);
    double st = 0.0, sy = 0.0;
    for (std::size_t i = i0; i <= i1; ++i) {
        st += static_cast<double>(i) / fs;
        sy += edc[i];
    }
    const double mt = st / n, my = sy / n;
    double sxx = 0.0, sxy = 0.0, syy = 0.0;
    for (std::size_t i = i0; i <= i1; ++i) {
        const double dt = static_cast<double>(i) / fs - mt, dy = edc[i] - my;
        sxx += dt * dt;
        sxy += dt * dy;
        syy += dy * dy;
    }
    if (sxx <= 0.0) return f;
    f.slopeDbPerSecond = sxy / sxx;
    f.interceptDb = my - f.slopeDbPerSecond * mt;
    f.correlation = syy > 0.0 ? std::abs(sxy / std::sqrt(sxx * syy)) : 0.0;
    if (f.slopeDbPerSecond < 0.0) {
        f.seconds = -60.0 / f.slopeDbPerSecond;
        f.valid = true;
    }
    return f;
}

std::vector<double> energyTimeCurve(std::span<const double> ir) {
    const std::size_t len = ir.size();
    if (len < 2) return std::vector<double>(len, 0.0);
    const std::size_t n = std::max<std::size_t>(8, nextPowerOfTwo(len));
    std::vector<double> x(n, 0.0);
    std::copy(ir.begin(), ir.end(), x.begin());
    const std::size_t nb = n / 2 + 1;
    std::vector<Complex> X(nb);
    makeRealFft(n)->forward(x.data(), X.data());
    std::vector<Complex> a(n, Complex{});
    a[0] = X[0];
    for (std::size_t k = 1; k < nb - 1; ++k) a[k] = 2.0 * X[k];
    a[nb - 1] = X[nb - 1];
    makeComplexFft(n)->inverse(a.data(), a.data());
    std::vector<double> env(len);
    for (std::size_t i = 0; i < len; ++i) env[i] = std::norm(a[i]);
    return env;
}

FrequencyResponse irFrequencyResponse(std::span<const double> ir, double fs, std::size_t zeroIndex) {
    FrequencyResponse r;
    if (ir.size() < 4) return r;
    const std::size_t n = nextPowerOfTwo(ir.size());
    std::vector<double> x(n, 0.0);
    std::copy(ir.begin(), ir.end(), x.begin());
    std::vector<Complex> X(n / 2 + 1);
    makeRealFft(n)->forward(x.data(), X.data());
    for (std::size_t k = 1; k < X.size(); ++k) {
        const double f = static_cast<double>(k) * fs / static_cast<double>(n);
        const Complex h = X[k] * std::polar(1.0, kTwoPi * f * static_cast<double>(zeroIndex) / fs);
        r.freq.push_back(f);
        r.magnitudeDb.push_back(amplitudeToDb(std::abs(h)));
        r.phaseDeg.push_back(radToDeg(std::arg(h)));
    }
    return r;
}

FrequencyResponse frequencyDependentWindow(std::span<const double> ir, double fs, std::size_t peak, double cycles,
                                           double fMin, double fMax, int ppo) {
    FrequencyResponse r;
    if (ir.empty() || fMin <= 0.0 || fMax <= fMin || ppo < 1) return r;
    peak = std::min(peak, ir.size() - 1);
    const std::size_t lead = std::min<std::size_t>(peak, static_cast<std::size_t>(std::llround(0.0005 * fs)));
    const double step = std::pow(2.0, 1.0 / ppo);
    for (double f = fMin; f <= fMax * (1.0 + 1e-9) && f < fs / 2.0; f *= step) {
        const auto len = static_cast<std::size_t>(std::llround(std::max(cycles / f, 4.0 / fs) * fs));
        const std::size_t start = peak - lead;
        const std::size_t stop = std::min(ir.size(), peak + len);
        const std::size_t flatEnd = peak + len / 2;
        const double w = kTwoPi * f / fs;
        Complex acc{};
        for (std::size_t i = start; i < stop; ++i) {
            double win = 1.0;
            if (i < peak && lead > 0)
                win = 0.5 * (1.0 - std::cos(kPi * static_cast<double>(i - start) / static_cast<double>(lead)));
            else if (i > flatEnd && stop > flatEnd)
                win = 0.5 * (1.0 + std::cos(kPi * static_cast<double>(i - flatEnd) / static_cast<double>(stop - flatEnd)));
            const double ph = -w * (static_cast<double>(i) - static_cast<double>(peak));
            acc += ir[i] * win * Complex(std::cos(ph), std::sin(ph));
        }
        r.freq.push_back(f);
        r.magnitudeDb.push_back(amplitudeToDb(std::abs(acc)));
        r.phaseDeg.push_back(radToDeg(std::arg(acc)));
    }
    return r;
}

Spectrogram computeSpectrogram(std::span<const double> x, double fs, std::size_t fftSize, std::size_t hop) {
    Spectrogram s;
    if (x.size() < fftSize || hop == 0) return s;
    FrameSpectrum fsx(fftSize, WindowType::Hann);
    s.bins = fsx.bins();
    s.freqs = binFrequencies(fftSize, fs);
    std::vector<double> p(s.bins);
    for (std::size_t start = 0; start + fftSize <= x.size(); start += hop) {
        fsx.power(x.data() + start, p.data());
        s.times.push_back((static_cast<double>(start) + static_cast<double>(fftSize) / 2.0) / fs);
        for (double v : p) s.db.push_back(static_cast<float>(meanSquareToDbfs(v)));
    }
    return s;
}

IrAnalysis analyzeImpulseResponse(std::span<const double> ir, double fs, const IrAnalysisConfig& cfg, std::size_t zero) {
    IrAnalysis a;
    a.fs = fs;
    a.length = ir.size();
    if (ir.size() < 256 || fs <= 0.0) return a;

    a.onsetIndex = findOnset(ir, -20.0);
    std::size_t pk = 0;
    for (std::size_t i = 1; i < ir.size(); ++i)
        if (std::abs(ir[i]) > std::abs(ir[pk])) pk = i;
    a.peakIndex = pk;
    a.onsetMs = (static_cast<double>(a.onsetIndex) - static_cast<double>(zero)) * 1000.0 / fs;
    a.peakMs = (static_cast<double>(pk) - static_cast<double>(zero)) * 1000.0 / fs;
    a.distanceM = std::max(0.0, a.peakMs) / 1000.0 * cfg.speedOfSound;

    // Energy-time curve
    const auto etc = energyTimeCurve(ir);
    const double emax = *std::max_element(etc.begin(), etc.end());
    a.etcDb.resize(etc.size());
    for (std::size_t i = 0; i < etc.size(); ++i) a.etcDb[i] = static_cast<float>(powerToDb(etc[i] / std::max(emax, kMinPower)));

    const std::size_t on = a.onsetIndex;
    const auto fromOnset = [&](const std::vector<double>& v) { return std::span<const double>(v).subspan(on); };

    // Broadband Z and A
    {
        const std::vector<double> z(ir.begin(), ir.end());
        a.broadbandZ = analyzeBand(fromOnset(z), fromOnset(z), 0, fs, cfg, "Z", 0.0);
        std::vector<double> wa(ir.begin(), ir.end());
        auto fa = makeWeightingFilter(Weighting::A, fs);
        fa.process(wa.data(), wa.data(), wa.size());
        a.broadbandA = analyzeBand(fromOnset(wa), fromOnset(wa), 0, fs, cfg, "A", 0.0);
    }

    auto bandSignals = [&](double lower, double upper, std::vector<double>& rev, std::vector<double>& zp) {
        auto bp = butterworthBandpass(3, lower, upper, fs);
        rev.assign(ir.begin(), ir.end());
        if (cfg.reverseFiltering) {
            std::reverse(rev.begin(), rev.end());
            bp.reset();
            bp.process(rev.data(), rev.data(), rev.size());
            std::reverse(rev.begin(), rev.end());
        } else {
            bp.reset();
            bp.process(rev.data(), rev.data(), rev.size());
        }
        zp.assign(ir.begin(), ir.end());
        filtfilt(bp, zp);
    };

    if (cfg.bandFraction == 1 || cfg.bandFraction == 3) {
        for (const Band& b : makeFractionalOctaveBands(cfg.bandFraction, cfg.fMin * 0.99, cfg.fMax * 1.01)) {
            if (b.upper >= 0.48 * fs) continue;
            std::vector<double> rev, zp;
            bandSignals(b.lower, b.upper, rev, zp);
            const std::size_t margin = std::min<std::size_t>(on, static_cast<std::size_t>(std::llround(fs / (b.upper - b.lower))));
            a.bands.push_back(analyzeBand(fromOnset(rev), std::span<const double>(zp).subspan(on - margin), margin, fs, cfg,
                                          frequencyLabel(b.nominal), b.nominal));
        }
    }

    if (cfg.computeSti && 8000.0 * std::sqrt(2.0) < 0.48 * fs) {
        std::vector<std::vector<double>> energies;
        for (const Band& b : makeFractionalOctaveBands(1, 120.0, 8500.0)) {
            std::vector<double> rev, zp;
            bandSignals(b.lower, b.upper, rev, zp);
            const std::size_t margin = std::min<std::size_t>(on, static_cast<std::size_t>(std::llround(fs / (b.upper - b.lower))));
            std::vector<double> e(zp.size() - (on - margin));
            for (std::size_t i = 0; i < e.size(); ++i) e[i] = zp[on - margin + i] * zp[on - margin + i];
            const LundebyResult L = lundeby(std::span<const double>(e).subspan(margin), fs);
            e.resize(std::min(e.size(), margin + L.truncation));
            for (double& v : e) v -= L.noisePower;  // remove the measurement noise floor
            energies.push_back(std::move(e));
        }
        if (energies.size() == 7) a.sti = computeStiFromEnergy(energies, fs, cfg.sti);
    }

    // Reflections: local maxima of the ETC after the direct sound that stand out from their surroundings. A peak
    // must be at least `reflectionProminenceDb` above the median ETC within +-5 ms (direct sound and pre-delay
    // excluded); the envelope of a diffuse field almost never does that, so it no longer floods the list.
    {
        const auto w = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(0.0005 * fs)));
        const auto around = std::max<std::size_t>(w + 1, static_cast<std::size_t>(std::llround(0.005 * fs)));
        const std::size_t begin = pk + w;
        const std::size_t stop = etc.size();  // the level threshold, not the decay truncation, limits the search
        const double direct = etc[pk];
        const double prominence = std::pow(10.0, cfg.reflectionProminenceDb / 10.0);
        std::vector<double> local;
        std::vector<Reflection> found;
        for (std::size_t i = begin; i + w < stop; ++i) {
            const double v = etc[i];
            const double lvl = powerToDb(v / direct);
            if (lvl < cfg.reflectionThresholdDb) continue;
            bool isMax = true;
            for (std::size_t j = i - w; j <= i + w && isMax; ++j)
                if (j != i && etc[j] > v) isMax = false;
            if (!isMax) continue;
            if (cfg.reflectionProminenceDb > 0.0) {
                // It must stand out on both sides: the larger of the medians before and after the peak.
                auto medianOf = [&](std::size_t from, std::size_t to) {
                    local.assign(etc.begin() + static_cast<std::ptrdiff_t>(from), etc.begin() + static_cast<std::ptrdiff_t>(to));
                    if (local.empty()) return 0.0;
                    std::nth_element(local.begin(), local.begin() + static_cast<std::ptrdiff_t>(local.size() / 2), local.end());
                    return local[local.size() / 2];
                };
                const std::size_t lo = std::max(begin, i > around ? i - around : 0);
                const std::size_t hi = std::min(stop, i + around + 1);
                const double before = i > lo + w ? medianOf(lo, i - w) : 0.0;
                const double after = hi > i + w + 1 ? medianOf(i + w + 1, hi) : 0.0;
                if (v < prominence * std::max(before, after)) continue;
            }
            Reflection r;
            r.timeMs = (static_cast<double>(i) - static_cast<double>(pk)) * 1000.0 / fs;
            r.levelDb = lvl;
            r.pathDifferenceM = r.timeMs / 1000.0 * cfg.speedOfSound;
            found.push_back(r);
            i += w;
        }
        std::sort(found.begin(), found.end(), [](const auto& x, const auto& y) { return x.levelDb > y.levelDb; });
        if (found.size() > static_cast<std::size_t>(cfg.maxReflections)) found.resize(static_cast<std::size_t>(cfg.maxReflections));
        std::sort(found.begin(), found.end(), [](const auto& x, const auto& y) { return x.timeMs < y.timeMs; });
        a.reflections = std::move(found);
    }
    a.valid = true;
    return a;
}

}  // namespace aether::dsp
