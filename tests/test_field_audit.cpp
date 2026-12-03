// SPDX-License-Identifier: GPL-3.0-or-later
// Regression tests for the defects found in the field audit (docs/FIELD_AUDIT.md, AUD-01 ... AUD-16).
#include "test_util.hpp"

#include "aether/audio/file_backend.hpp"
#include "aether/audio/ring_buffer.hpp"
#include "aether/data/json_io.hpp"
#include "aether/dsp/align.hpp"
#include "aether/dsp/assist.hpp"
#include "aether/dsp/biquad.hpp"
#include "aether/dsp/delay.hpp"
#include "aether/dsp/generator.hpp"
#include "aether/dsp/ir.hpp"
#include "aether/dsp/random.hpp"
#include "aether/dsp/spectrum.hpp"
#include "aether/dsp/spl.hpp"
#include "aether/dsp/transfer.hpp"
#include "aether/dsp/truepeak.hpp"
#include "aether/engine/audio_engine.hpp"
#include "aether/engine/line_check.hpp"

#include <catch_amalgamated.hpp>

#include <chrono>
#include <format>
#include <mutex>
#include <thread>

using namespace aether;
using Catch::Approx;

namespace {

constexpr double kFs = 48000.0;
void waitSeconds(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }

std::vector<double> whiteNoise(std::size_t n, std::uint64_t seed, double rms) {
    dsp::Random r(seed);
    std::vector<double> x(n);
    for (auto& v : x) v = r.gaussian() * rms;
    return x;
}

// Virtual-cable rig: output ch0 = generator, input ch0 = reference (can be cut), input ch1 = 0.5 * ch0 delayed.
struct FaultRig {
    std::unique_ptr<engine::AudioEngine> eng;
    audio::FileBackend* fb = nullptr;
    engine::ChannelId ref = -1, meas = -1;
    int generator = 0;
    std::shared_ptr<std::atomic<bool>> cutRef = std::make_shared<std::atomic<bool>>(false);
    explicit FaultRig(std::size_t delay = 48) {
        auto owned = std::make_unique<audio::FileBackend>();
        fb = owned.get();
        auto line = std::make_shared<std::vector<float>>(delay + 1, 0.0f);
        auto pos = std::make_shared<std::size_t>(0);
        auto cut = cutRef;
        fb->createLoopback("fault", 2, kFs, [=](float* b, std::size_t frames, int) {
            for (std::size_t i = 0; i < frames; ++i) {
                const float x = b[i * 2];
                (*line)[*pos] = x;
                const float y = (*line)[(*pos + 1) % (delay + 1)];
                *pos = (*pos + 1) % (delay + 1);
                b[i * 2 + 1] = 0.5f * y;
                if (cut->load()) b[i * 2] = 0.0f;
            }
        });
        auto sys = std::make_unique<audio::AudioSystem>();
        sys->addBackend(std::move(owned));
        eng = std::make_unique<engine::AudioEngine>(std::move(sys));
        audio::StreamConfig c;
        c.deviceId = "loopback:fault";
        c.sampleRate = kFs;
        c.bufferFrames = 256;
        std::string err;
        REQUIRE(eng->openOutput(c, &err));
        REQUIRE(eng->openInput(c, &err));
        ref = *eng->findChannel("loopback:fault#0");
        meas = *eng->findChannel("loopback:fault#1");
        engine::GeneratorSettings gs;
        gs.outputDeviceId = "loopback:fault";
        gs.routes = {{0, 0.0, true}};
        gs.signal.type = dsp::SignalType::PinkNoise;
        gs.signal.levelDbfs = -20.0;
        gs.fadeInMs = 20.0;
        generator = eng->addGenerator(gs);
        REQUIRE(eng->enableGenerator(generator, &err));
    }
};

double medianIn(const std::vector<double>& f, const std::vector<float>& v, double lo, double hi) {
    std::vector<float> s;
    for (std::size_t i = 0; i < f.size(); ++i)
        if (f[i] >= lo && f[i] <= hi) s.push_back(v[i]);
    if (s.empty()) return -999.0;
    std::nth_element(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(s.size() / 2), s.end());
    return s[s.size() / 2];
}

}  // namespace

// ------------------------------------------------------------------------------------------------ DSP / data
TEST_CASE("AUD-07 peak levels are inter-sample (true) peaks", "[audit][dsp]") {
    for (double f : {1000.0, 8000.0, 12000.0}) {
        double worst = 1e9, best = -1e9;
        for (int ph = 0; ph < 32; ++ph) {
            dsp::SplMeter m;
            dsp::SplConfig cfg;
            cfg.sampleRate = kFs;
            cfg.octaveBands = false;
            m.configure(cfg);
            std::vector<double> s(12000);
            const double phase = dsp::kTwoPi * f / kFs * (ph / 32.0);
            for (std::size_t i = 0; i < s.size(); ++i) s[i] = std::cos(dsp::kTwoPi * f * static_cast<double>(i) / kFs + phase);
            m.process(s.data(), s.size());
            worst = std::min(worst, m.levels().lzpkMax);
            best = std::max(best, m.levels().lzpkMax);
        }
        INFO("tone " << f << " Hz");
        CHECK(worst > 3.0103 - 0.25);  // sample peaks read 3.01 dB low at 12 kHz
        CHECK(best < 3.0103 + 0.05);   // and the interpolator must not over-read
    }
    // The detector itself on DC and a full-scale step: no overshoot beyond the step after the warm-up.
    dsp::TruePeakDetector d;
    double pk = 0.0;
    for (int i = 0; i < 100; ++i) pk = std::max(pk, d.process(0.5));
    CHECK(pk == Approx(0.5).margin(1e-9));
}

TEST_CASE("AUD-08 decay times are flagged against the ISO 3382 dynamic range", "[audit][dsp]") {
    auto analyse = [](double inrDb) {
        const auto n = static_cast<std::size_t>(kFs * 3);
        const auto c = whiteNoise(n, 10, 1.0);
        const auto bg = whiteNoise(n + 1000, 11, dsp::dbToAmplitude(-inrDb));
        std::vector<double> h(n + 1000, 0.0);
        for (std::size_t i = 0; i < n; ++i) h[1000 + i] = c[i] * std::exp(-3.0 * std::log(10.0) * static_cast<double>(i) / kFs);  // RT 1 s
        for (std::size_t i = 0; i < h.size(); ++i) h[i] += bg[i];
        dsp::IrAnalysisConfig cfg;
        cfg.bandFraction = 0;
        cfg.computeSti = false;
        return dsp::analyzeImpulseResponse(h, kFs, cfg, 0).broadbandZ;
    };
    const auto a = analyse(60.0);
    CHECK(a.t30RangeOk);
    CHECK(a.rtSource == "T30");
    CHECK(a.rtRangeOk);
    const auto b = analyse(41.0);  // INR ~40 dB: T20 meets the rule, T30 does not
    REQUIRE(b.t20.valid);
    CHECK(b.t20RangeOk);
    CHECK_FALSE(b.t30RangeOk);
    CHECK(b.rtSource == "T20");
    CHECK(b.rtRangeOk);
    CHECK(b.rt == Approx(1.0).margin(0.06));
    const auto c = analyse(31.0);  // INR ~30 dB: nothing meets the rule; still reported, flagged
    CHECK_FALSE(c.t20RangeOk);
    CHECK_FALSE(c.rtRangeOk);
}

TEST_CASE("AUD-11 a delay outside the search range is not valid", "[audit][dsp]") {
    dsp::SignalSpec s;
    s.type = dsp::SignalType::PinkNoise;
    s.levelDbfs = -20.0;
    auto src = dsp::makeSignalSource(s, kFs, 1);
    std::vector<float> x(static_cast<std::size_t>(kFs * 4));
    src->render(x.data(), x.size());
    auto delayed = [&](std::size_t d) {
        std::vector<float> y(x.size(), 0.0f);
        for (std::size_t i = 0; i + d < x.size(); ++i) y[i + d] = x[i];
        return y;
    };
    const auto in = dsp::findDelay(std::span<const float>(x), std::span<const float>(delayed(14400)), kFs);  // 300 ms
    CHECK(in.valid);
    CHECK(in.delaySeconds == Approx(0.3).margin(1e-4));
    const auto out = dsp::findDelay(std::span<const float>(x), std::span<const float>(delayed(57600)), kFs);  // 1.2 s > 1 s range
    CHECK_FALSE(out.valid);
}

TEST_CASE("AUD-06 per-frame fractional reference delay in the accumulator", "[audit][dsp]") {
    // y = x delayed by 10 samples; reading the reference only 9 samples back leaves 1 sample to the per-frame
    // rotation, which must give the same flat phase as reading it 10 samples back.
    const auto xd = whiteNoise(static_cast<std::size_t>(kFs * 4), 3, 0.1);
    std::vector<float> x(xd.begin(), xd.end()), y(x.size(), 0.0f);
    for (std::size_t i = 10; i < x.size(); ++i) y[i] = x[i - 10];
    const std::size_t n = 8192;
    for (double rot : {0.0, 1.0}) {
        dsp::TransferAccumulator acc;
        acc.configure(n, dsp::WindowType::Hann, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
        for (std::size_t e = n + 20; e <= x.size(); e += n / 2) acc.addFrame(x.data() + e - n - 9, y.data() + e - n, rot);
        dsp::TransferSpectra s;
        acc.appendSpectra(1, n / 2 + 1, kFs, s);
        dsp::TransferCurves c;
        dsp::deriveTransfer(s, {0.0, 0.0, false}, c);
        double maxPh = 0.0;
        for (std::size_t i = 0; i < c.freq.size(); ++i)
            if (c.freq[i] > 100 && c.freq[i] < 10000) maxPh = std::max(maxPh, std::abs(c.phaseDeg[i]));
        if (rot == 0.0)
            CHECK(maxPh > 30.0);  // one sample of uncompensated delay: 75 degrees at 10 kHz
        else
            CHECK(maxPh < 1.0);
    }
}

TEST_CASE("AUD-17 cross- and auto-spectra average the same frames", "[audit][dsp]") {
    // y = 0.5 x, frames read time-aligned: every frame has H = 0.5 exactly, so any difference between the frame
    // sets behind Gxy and Gxx shows up as a magnitude error.
    auto check = [](double fs, std::size_t n, std::size_t fifo, double seconds, bool mtw) {
        const auto xd = whiteNoise(static_cast<std::size_t>(fs * seconds), 17, 0.1);
        std::vector<float> x(xd.begin(), xd.end()), y(x.size());
        for (std::size_t i = 0; i < x.size(); ++i) y[i] = 0.5f * x[i];
        dsp::TransferSpectra s;
        auto run = [&](std::size_t size, std::size_t kLo, std::size_t kHi, std::size_t frames) {
            dsp::TransferAccumulator acc;
            acc.configure(size, dsp::WindowType::Hann, dsp::AverageMode::Fifo, frames, 1.0, dsp::TfAveraging::Vector);
            for (std::size_t e = size; e <= x.size(); e += size / 2) acc.addFrame(x.data() + e - size, y.data() + e - size);
            acc.appendSpectra(kLo, kHi, fs, s);
        };
        if (mtw) {
            // the engine's layout: every window averages over the same time span as `fifo` frames of the longest
            const auto w = dsp::designMultiTimeWindows(fs);
            for (const auto& m : w) run(m.fftSize, std::max<std::size_t>(m.kLo, 1), m.kHi, std::max<std::size_t>(1, fifo * w.front().fftSize / m.fftSize));
        } else {
            run(n, 1, n / 2 + 1, fifo);
        }
        dsp::TransferCurves c;
        dsp::deriveTransfer(s, {0.0, 0.0, false}, c);
        double worst = 0.0;
        for (std::size_t i = 0; i < c.freq.size(); ++i)
            if (c.freq[i] >= 30.0 && c.freq[i] <= 20000.0) worst = std::max(worst, std::abs(c.magnitudeDb[i] - dsp::amplitudeToDb(0.5)));
        return worst;
    };
    CHECK(check(48000.0, 32768, 32, 14.0, false) < 0.01);  // was 3.4 dB through the engine
    CHECK(check(48000.0, 65536, 16, 16.0, false) < 0.01);  // was up to 4.7 dB
    CHECK(check(48000.0, 0, 32, 16.0, true) < 0.01);       // MTW, FIFO 32: was 0.9 dB
    CHECK(check(192000.0, 0, 8, 8.0, true) < 0.01);        // 192 kHz default MTW: was 6 dB
}

TEST_CASE("AUD-19 reflection list holds discrete reflections, not the diffuse tail", "[audit][dsp]") {
    const std::size_t n = static_cast<std::size_t>(kFs * 1.5), t0 = 2000;
    std::vector<double> h(n, 0.0);
    const auto bg = whiteNoise(n, 31, dsp::dbToAmplitude(-70.0));
    const auto diff = whiteNoise(n, 32, dsp::dbToAmplitude(-35.0));
    for (std::size_t i = t0 + 480; i < n; ++i) h[i] += diff[i] * std::exp(-3.0 * std::log(10.0) * static_cast<double>(i - t0) / (0.8 * kFs));
    for (std::size_t i = 0; i < n; ++i) h[i] += bg[i];
    h[t0] += 1.0;
    const std::pair<double, double> truth[] = {{5.0, -6.0}, {12.0, -10.0}, {25.0, -15.0}};
    for (auto [ms, db] : truth) h[t0 + static_cast<std::size_t>(ms * kFs / 1000.0)] += dsp::dbToAmplitude(db);
    dsp::IrAnalysisConfig cfg;
    cfg.bandFraction = 0;
    cfg.computeSti = false;
    const auto a = dsp::analyzeImpulseResponse(h, kFs, cfg, 0);
    REQUIRE(a.reflections.size() == 3);  // was 20, 17 of them diffuse-field peaks
    for (std::size_t k = 0; k < 3; ++k) {
        CHECK(a.reflections[k].timeMs == Approx(truth[k].first).margin(0.05));
        CHECK(a.reflections[k].levelDb == Approx(truth[k].second).margin(0.6));
    }
}

TEST_CASE("R2-D1 alignment of two sources on a common time base", "[audit][dsp]") {
    // main = LR4 high-pass 90 Hz arriving at 20 ms; sub = LR4 low-pass 90 Hz arriving at 28 ms. Captured with
    // different delay compensation (20 / 33 ms) on different grids; the exact answer is: main 8 ms later.
    auto lp = dsp::butterworthLowpass(2, 90.0, kFs), hp = dsp::butterworthHighpass(2, 90.0, kFs);
    auto capture = [&](bool sub, double captureMs, const std::vector<double>& grid, double sign, std::vector<float>& mag, std::vector<float>& ph) {
        for (double f : grid) {
            const auto l = lp.response(f, kFs), hh = hp.response(f, kFs);
            const dsp::Complex v = sign * (sub ? l * l * std::polar(1.0, -dsp::kTwoPi * f * 0.028) : hh * hh * std::polar(1.0, -dsp::kTwoPi * f * 0.020)) *
                                   std::polar(1.0, dsp::kTwoPi * f * captureMs * 1e-3);
            mag.push_back(static_cast<float>(dsp::amplitudeToDb(std::abs(v))));
            ph.push_back(static_cast<float>(dsp::radToDeg(std::arg(v))));
        }
    };
    std::vector<double> gridA, gridB;
    for (double x = 20.0; x <= 20000.0; x *= std::pow(2.0, 1.0 / 24.0)) gridA.push_back(x);
    for (int k = 7; k <= 6827; ++k) gridB.push_back(k * kFs / 16384.0);
    for (double sign : {1.0, -1.0}) {  // the second run has the sub wired with inverted polarity
        std::vector<float> ma, pa, mb, pb;
        capture(false, 20.0, gridA, 1.0, ma, pa);
        capture(true, 33.0, gridB, sign, mb, pb);
        const dsp::SourceResponse A{gridA, ma, pa, 20.0}, B{gridB, mb, pb, 33.0};
        const auto ra = dsp::responseOnGrid(A, gridA), rb = dsp::responseOnGrid(B, gridA);
        const auto r = dsp::findAlignment(gridA, ra, rb, 64.0, 127.0, 20.0, true);
        INFO("sub polarity sign " << sign);
        REQUIRE(r.valid);
        CHECK(r.delayMs == Approx(-8.0).margin(0.01));  // B must come 8 ms earlier = delay the main by 8 ms
        CHECK(r.invert == (sign < 0));
        CHECK(r.efficiencyPercent > 99.5);
        // the predicted sum with the found correction is flat (LR4 sums to an all-pass)
        const dsp::SourceResponse Bc{gridB, mb, pb, 33.0, r.delayMs, 0.0, r.invert};
        const auto rbc = dsp::responseOnGrid(Bc, gridA);
        for (std::size_t i = 0; i < gridA.size(); ++i)
            if (gridA[i] > 30.0 && gridA[i] < 300.0) CHECK(dsp::amplitudeToDb(std::abs(ra[i] + rbc[i])) == Approx(0.0).margin(0.05));
    }
}

TEST_CASE("R2-D3 unwrapped phase is not thrown off by out-of-band noise", "[audit][dsp]") {
    // Simulated captures on a 16K FFT grid: main = LR4 high-pass 90 Hz, sub = LR4 low-pass 90 Hz, aligned (in
    // phase through the crossover). Where a source has no output its measured phase is noise: the sub above
    // 400 Hz, the main below 30 Hz (random phase, -50 dB, coherence 0.1; a few noise bins reach -35 dB).
    auto lp = dsp::butterworthLowpass(2, 90.0, kFs), hp = dsp::butterworthHighpass(2, 90.0, kFs);
    std::vector<double> grid;
    for (int k = 7; k <= 6827; ++k) grid.push_back(k * kFs / 16384.0);
    const std::size_t n = grid.size();
    auto nearest = [&](double f) {
        return static_cast<std::size_t>(std::lower_bound(grid.begin(), grid.end(), f) - grid.begin());
    };
    // the method used before: unwrap every point, then shift so the value at 1 kHz lies in (-180, 180]
    auto oldMethod = [&](const std::vector<double>& deg) {
        std::vector<double> rad(n);
        for (std::size_t i = 0; i < n; ++i) rad[i] = dsp::degToRad(deg[i]);
        auto u = dsp::unwrapPhase(rad);
        const std::size_t k = nearest(1000.0);
        const double shift = dsp::kTwoPi * std::round((dsp::wrapPhase(u[k]) - u[k]) / dsp::kTwoPi);
        for (auto& v : u) v = dsp::radToDeg(v + shift);
        return u;
    };
    int oldWrong = 0;
    for (std::uint64_t seed = 1; seed <= 5; ++seed) {
        dsp::Random rnd(seed);
        std::vector<double> mainDeg(n), subDeg(n);
        std::vector<bool> mainValid(n), subValid(n);
        for (std::size_t i = 0; i < n; ++i) {
            const double f = grid[i];
            const auto l = lp.response(f, kFs), h = hp.response(f, kFs);
            auto source = [&](dsp::Complex v, bool noise, std::vector<double>& deg, std::vector<bool>& valid) {
                double magDb = dsp::amplitudeToDb(std::abs(v)), coh = 0.98;
                deg[i] = dsp::radToDeg(std::arg(v));
                if (noise) {
                    magDb = rnd.uniform() < 0.02 ? -35.0 : -50.0;
                    coh = 0.1;
                    deg[i] = rnd.uniform() * 360.0 - 180.0;
                }
                valid[i] = magDb >= -40.0 && coh >= 0.3;  // the app's rule: within 40 dB of the peak, coherence >= 30 %
            };
            source(h * h, f < 30.0, mainDeg, mainValid);
            source(l * l, f > 400.0, subDeg, subValid);
        }
        const auto oldMain = oldMethod(mainDeg), oldSub = oldMethod(subDeg);
        const std::size_t k90 = nearest(90.0);
        if (std::abs(oldSub[k90] - oldMain[k90]) > 359.0) ++oldWrong;

        const dsp::PhaseCurve mainCurve{grid, dsp::unwrapForDisplay(grid, mainDeg, mainValid)};
        const auto sub = dsp::unwrapForDisplay(grid, subDeg, subValid, 1000.0, &mainCurve);
        INFO("seed " << seed);
        CHECK(std::abs(mainCurve.deg[nearest(1000.0)]) <= 180.0);  // anchored at 1 kHz
        for (std::size_t i = 0; i < n; ++i) {
            CHECK(std::isfinite(sub[i]) == subValid[i]);  // noise is not drawn
            if (grid[i] >= 64.0 && grid[i] <= 127.0) CHECK(sub[i] == Approx(mainCurve.deg[i]).margin(1.0));  // in phase -> overlap
        }
        // alone (no reference), the sub is anchored at its shown point nearest 1 kHz
        const auto alone = dsp::unwrapForDisplay(grid, subDeg, subValid);
        std::size_t top = 0;
        for (std::size_t i = 0; i < n; ++i)
            if (subValid[i]) top = i;
        CHECK(grid[top] < 400.0);
        CHECK(std::abs(alone[top]) <= 180.0);
    }
    INFO("the old method put the sub a whole number of turns away from the main in " << oldWrong << " of 5 runs");
    CHECK(oldWrong >= 3);
}

TEST_CASE("R2-D3b a predicted sum's coherence follows the louder source", "[audit][dsp]") {
    // H1 capture with 16 averages: in band coherence 0.99; a source with no output there reads ~1/16 at -60 dB.
    const dsp::Complex main{1.0, 0.0}, subOutOfBand = std::polar(dsp::dbToAmplitude(-60.0), 1.0);
    const double sumCoh = dsp::combinedCoherence(main, subOutOfBand, 0.99, 1.0 / 16.0, false);
    CHECK(sumCoh > 0.98);                    // the rule used before (the weaker input) gave 0.0625
    CHECK(sumCoh <= 0.99);                   // never better than the input that carries the sum
    // two equal in-phase sources captured separately: the signals add in amplitude, the independent noises in
    // power, so the signal-to-noise ratio doubles (4 -> 8, coherence 0.8 -> 8/9)
    CHECK(dsp::combinedCoherence(main, main, 0.8, 0.8, false) == Approx(8.0 / 9.0).margin(1e-9));
    // a sum that cancels is noise
    CHECK(dsp::combinedCoherence(main, -main, 0.95, 0.95, false) < 1e-9);
    // a ratio: the relative errors add (both 0.5 -> noise-to-signal 1 + 1 -> 1/3)
    CHECK(dsp::combinedCoherence(main, main, 0.5, 0.5, true) == Approx(1.0 / 3.0).margin(1e-9));
    CHECK(dsp::combinedCoherence(main, main, 1.0, 1.0, true) == Approx(1.0));
}

TEST_CASE("R2-D7 tone level does not depend on where the tone falls between bins", "[audit][dsp]") {
    // A -20 dBFS tone (AES17) anywhere between two bins: the RTA line level scallops (Hann: -1.42 dB half a bin
    // off), the tone level (power of the whole main lobe) does not.
    const std::size_t n = 16384;
    const double df = kFs / static_cast<double>(n);
    for (auto w : {dsp::WindowType::Hann, dsp::WindowType::BlackmanHarris, dsp::WindowType::FlatTop}) {
        dsp::FrameSpectrum spec(n, w);
        std::vector<double> x(n), p(spec.bins());
        double worstLine = 0.0;
        for (double offset : {0.0, 0.125, 0.25, 0.375, 0.5}) {
            const double f = (683.0 + offset) * df;  // about 2 kHz
            for (std::size_t i = 0; i < n; ++i) x[i] = dsp::dbToAmplitude(-20.0) * std::sin(dsp::kTwoPi * f * static_cast<double>(i) / kFs + 0.3);
            spec.power(x.data(), p.data());
            const auto h = dsp::analyzeHarmonics(p, kFs, w);
            REQUIRE(h.valid);
            INFO(dsp::windowName(w) << ", offset " << offset << " bin");
            CHECK(dsp::meanSquareToDbfs(h.fundamentalPower) == Approx(-20.0).margin(0.02));
            CHECK(h.fundamentalHz == Approx(f).margin(0.2 * df));
            const double line = dsp::meanSquareToDbfs(*std::max_element(p.begin(), p.end()) * spec.sineCorrection());
            worstLine = std::min(worstLine, line + 20.0);
        }
        if (w == dsp::WindowType::Hann) CHECK(worstLine < -1.3);  // the line level the readout replaces
    }
}

TEST_CASE("R3-F1 ring-out finder lists the tones standing out of the noise", "[audit][dsp]") {
    CHECK(dsp::noteName(440.0) == "A4 +0 c");
    CHECK(dsp::noteName(261.6256) == "C4 +0 c");
    CHECK(dsp::noteName(1250.0) == "D#6 +8 c");
    // 16 averaged Hann frames (16K) of white noise at -40 dBFS, plus three tones (feedback building up).
    const std::size_t n = 16384;
    dsp::FrameSpectrum spec(n, dsp::WindowType::Hann);
    std::vector<double> x(n), p(spec.bins()), acc(spec.bins(), 0.0);
    const std::array<double, 3> tones{315.0, 1250.7, 4003.0}, levels{-20.0, -25.0, -30.0};
    auto spectrumDb = [&](bool withTones) {
        std::fill(acc.begin(), acc.end(), 0.0);
        dsp::Random rnd(7);
        for (int frame = 0; frame < 16; ++frame) {
            for (std::size_t i = 0; i < n; ++i) {
                const double t = static_cast<double>(frame * n + i) / kFs;
                double v = rnd.gaussian() * dsp::dbToAmplitude(-40.0) / std::sqrt(2.0);
                if (withTones)
                    for (std::size_t k = 0; k < tones.size(); ++k) v += dsp::dbToAmplitude(levels[k]) * std::sin(dsp::kTwoPi * tones[k] * t);
                x[i] = v;
            }
            spec.power(x.data(), p.data());
            for (std::size_t k = 0; k < p.size(); ++k) acc[k] += p[k] / 16.0;
        }
        std::vector<double> f;
        std::vector<float> db;
        for (std::size_t k = 1; k < acc.size(); ++k) {
            f.push_back(static_cast<double>(k) * kFs / static_cast<double>(n));
            db.push_back(static_cast<float>(dsp::meanSquareToDbfs(acc[k] * spec.sineCorrection())));
        }
        return std::pair{f, db};
    };
    const auto [f, db] = spectrumDb(true);
    const auto peaks = dsp::findRingingPeaks(f, db, 10.0);
    REQUIRE(peaks.size() == 3);
    for (std::size_t k = 0; k < 3; ++k) {
        INFO("tone " << tones[k]);
        CHECK(peaks[k].frequencyHz == Approx(tones[k]).margin(0.3 * kFs / static_cast<double>(n)));  // strongest first
        CHECK(peaks[k].prominenceDb > 10.0);
    }
    CHECK(peaks[1].note == dsp::noteName(1250.7));
    const auto [fn, dbn] = spectrumDb(false);
    CHECK(dsp::findRingingPeaks(fn, dbn, 10.0).empty());  // averaged noise alone raises no alarm
}

TEST_CASE("R3-F2 EQ suggestion recovers known filters and leaves cancellations alone", "[audit][dsp]") {
    // deviation (measured - target): +6 dB @ 250 Hz Q 2, +4 dB @ 2.5 kHz Q 4, a broad -3 dB dip @ 8 kHz Q 0.7 and a
    // narrow -15 dB notch @ 1 kHz Q 12 (a reflection cancelling the direct sound).
    std::vector<double> f, dev;
    for (double x = 20.0; x <= 20000.0; x *= std::pow(2.0, 1.0 / 48.0)) {
        f.push_back(x);
        dev.push_back(dsp::peakingResponseDb(x, 250.0, 6.0, 2.0) + dsp::peakingResponseDb(x, 2500.0, 4.0, 4.0) +
                      dsp::peakingResponseDb(x, 8000.0, -3.0, 0.7) + dsp::peakingResponseDb(x, 1000.0, -15.0, 12.0));
    }
    CHECK(dsp::peakingResponseDb(250.0, 250.0, 6.0, 2.0) == Approx(6.0).margin(1e-9));
    const auto s = dsp::suggestEq(f, dev);
    std::string list;
    for (const auto& b : s.bands) list += std::format("{:.0f} Hz {:+.1f} dB Q {:.2f}; ", b.frequencyHz, b.gainDb, b.q);
    for (double d : s.skippedDipsHz) list += std::format("skipped dip {:.0f} Hz; ", d);
    INFO("bands: " << list);
    auto bandNear = [&](double hz) -> const dsp::EqBand* {
        for (const auto& b : s.bands)
            if (b.frequencyHz > hz / std::pow(2.0, 1.0 / 6.0) && b.frequencyHz < hz * std::pow(2.0, 1.0 / 6.0)) return &b;
        return nullptr;
    };
    const auto* b250 = bandNear(250.0);
    const auto* b2k5 = bandNear(2500.0);
    const auto* b8k = bandNear(8000.0);
    REQUIRE(b250);
    REQUIRE(b2k5);
    REQUIRE(b8k);
    CHECK(b250->gainDb == Approx(-6.0).margin(0.6));
    CHECK(b250->q == Approx(2.0).epsilon(0.3));
    CHECK(b2k5->gainDb == Approx(-4.0).margin(0.6));
    CHECK(b2k5->q == Approx(4.0).epsilon(0.3));
    CHECK(b8k->gainDb > 0.0);
    CHECK(b8k->gainDb <= 3.0);                      // boosts are capped
    for (const auto& b : s.bands)
        if (b.frequencyHz > 800.0 && b.frequencyHz < 1250.0) CHECK(b.gainDb <= 0.0);  // never fill the cancellation
    REQUIRE_FALSE(s.skippedDipsHz.empty());
    CHECK(s.skippedDipsHz.front() == Approx(1000.0).epsilon(0.05));
    CHECK(s.skippedDipsHz.size() == 1);  // the notch once, not its shoulders again
    // Where EQ can work (outside the cancellation), what is left is small.
    double sq = 0.0, worst = 0.0;
    int count = 0;
    for (std::size_t i = 0; i < f.size(); ++i) {
        if (f[i] < 60.0 || f[i] > 16000.0 || (f[i] > 800.0 && f[i] < 1250.0)) continue;
        const double res = dev[i] + s.correctionDb[i];
        sq += res * res;
        worst = std::max(worst, std::abs(res));
        ++count;
    }
    INFO("residual outside the notch: rms " << std::sqrt(sq / count) << " dB, worst " << worst << " dB; " << s.bands.size() << " bands");
    CHECK(std::sqrt(sq / count) < 0.5);
    CHECK(worst < 1.5);
    CHECK(s.rmsAfterDb < s.rmsBeforeDb);
    CHECK(s.bands.size() <= 5);
}

TEST_CASE("R2-D1 trace alignment offsets survive a save", "[audit][data]") {
    data::Trace t;
    t.id = "x";
    t.kind = data::TraceKind::Transfer;
    t.alignDelayMs = -8.25;
    t.alignGainDb = 1.5;
    t.alignInvert = true;
    data::Trace back;
    data::fromJson(data::toJson(t, false), back);
    CHECK(back.alignDelayMs == -8.25);
    CHECK(back.alignGainDb == 1.5);
    CHECK(back.alignInvert);
}

TEST_CASE("AUD-15/16 partial settings updates keep the other settings", "[audit][data]") {
    engine::TransferConfig t;
    t.averagingType = dsp::TfAveraging::Polar;
    data::fromJson(nlohmann::json{{"smoothingFraction", 12}}, t);
    CHECK(t.averagingType == dsp::TfAveraging::Polar);
    CHECK(t.smoothingFraction == 12.0);
    data::fromJson(nlohmann::json{{"averagingType", "Complex"}}, t);
    CHECK(t.averagingType == dsp::TfAveraging::Vector);

    engine::GeneratorSettings g;
    g.mode = engine::GeneratorMode::MultiMono;
    g.routes = {{0, 0.0, true}, {1, -3.0, true}};
    data::fromJson(nlohmann::json{{"fadeInMs", 100.0}}, g);
    CHECK(g.routes.size() == 2);
    CHECK(g.mode == engine::GeneratorMode::MultiMono);
    CHECK(g.fadeInMs == 100.0);
    data::fromJson(nlohmann::json{{"signal", {{"type", "White noise"}}}}, g);
    CHECK(g.routes.size() == 2);
    data::fromJson(nlohmann::json{{"routes", nlohmann::json::array({{{"channel", 3}, {"trimDb", 0.0}, {"enabled", true}}})}}, g);
    REQUIRE(g.routes.size() == 1);
    CHECK(g.routes[0].channel == 3);

    audio::StreamConfig sc;
    sc.mode = audio::ShareMode::Exclusive;
    sc.preferredFormat = audio::SampleFormat::Int24;
    data::fromJson(nlohmann::json{{"bufferFrames", 480}}, sc);
    CHECK(sc.mode == audio::ShareMode::Exclusive);
    CHECK(sc.preferredFormat == audio::SampleFormat::Int24);
}

// ------------------------------------------------------------------------------------------------ engine (real time)
TEST_CASE("AUD-01 a generator is muted when its output device is lost and stays off after reconnection", "[engine][audit]") {
    FaultRig rig;
    waitSeconds(1.0);
    CHECK(rig.eng->meter(rig.ref).rmsDbfs > -30.0);
    rig.fb->setLoopbackPlugged("fault", false);
    waitSeconds(1.5);
    const auto st = rig.eng->generatorStatus(rig.generator);
    CHECK_FALSE(st.enabled);
    CHECK(st.error.rfind("muted:", 0) == 0);
    rig.fb->setLoopbackPlugged("fault", true);
    waitSeconds(3.5);  // the engine reconnects within ~2 s
    CHECK(rig.eng->outputs().front().lost == false);
    std::vector<float> recent;
    REQUIRE(rig.eng->recentSamples(rig.ref, 9600, recent));
    float peak = 0.0f;
    for (float v : recent) peak = std::max(peak, std::abs(v));
    CHECK(peak == 0.0f);  // nothing comes back on its own
    std::string err;
    REQUIRE(rig.eng->enableGenerator(rig.generator, &err));  // explicit re-enable works
    waitSeconds(0.8);
    CHECK(rig.eng->meter(rig.ref).rmsDbfs > -30.0);
}

TEST_CASE("AUD-03 reference loss is flagged and does not corrupt the average", "[engine][audit]") {
    for (auto mode : {dsp::AverageMode::Fifo, dsp::AverageMode::Exponential, dsp::AverageMode::Infinite}) {
        FaultRig rig;
        engine::TransferConfig tc;
        tc.reference = rig.ref;
        tc.measurement = rig.meas;
        tc.multiTimeWindow = false;
        tc.fftSize = 16384;
        tc.averaging = mode;
        tc.delayMs = 1.0;
        auto tf = rig.eng->addTransferEngine("TF", tc);
        waitSeconds(3.0);
        auto before = tf->result();
        REQUIRE(before);
        CHECK_FALSE(before->referenceLost);
        rig.cutRef->store(true);
        waitSeconds(2.5);
        auto after = tf->result();
        REQUIRE(after);
        INFO("averaging " << dsp::averageModeName(mode));
        CHECK(after->referenceLost);
        CHECK_FALSE(after->stale);
        CHECK(medianIn(after->freq, after->magnitudeDb, 200, 5000) == Approx(-6.02).margin(0.05));
        CHECK(medianIn(after->freq, after->coherence, 200, 5000) > 0.99);
        rig.cutRef->store(false);
        waitSeconds(1.5);
        CHECK_FALSE(tf->result()->referenceLost);
    }
}

TEST_CASE("AUD-24 RTA THD+N of a clean tone is not limited by the display window", "[engine][audit]") {
    // A -20 dBFS sine half a bin off-centre (16K FFT at 48 kHz), analysed on the cable's input 1 with the default
    // Hann window. The tone is digitally clean, so THD and THD+N must read near zero.
    FaultRig rig;
    auto gs = rig.eng->generatorSettings(rig.generator).value();
    gs.signal.type = dsp::SignalType::Sine;
    gs.signal.frequency = 341.5 * kFs / 16384.0;  // 1000.49 Hz
    gs.signal.levelDbfs = -20.0;
    std::string err;
    REQUIRE(rig.eng->updateGenerator(rig.generator, gs, &err));
    waitSeconds(0.8);  // the rig started with pink noise: keep it out of the analyser's first frames
    engine::SpectrumConfig sc;
    sc.channel = rig.ref;
    sc.fftSize = 16384;
    sc.window = dsp::WindowType::Hann;
    sc.harmonicAnalysis = true;
    auto rta = rig.eng->addSpectrumEngine("RTA", sc);
    waitSeconds(3.0);
    auto r = rta->result();
    REQUIRE(r);
    REQUIRE(r->harmonics.valid);
    CHECK(r->harmonics.fundamentalHz == Approx(gs.signal.frequency).margin(0.5));
    CHECK(dsp::meanSquareToDbfs(r->harmonics.fundamentalPower) + r->offsetDb == Approx(-20.0).margin(0.05));  // tone level
    CHECK(r->harmonics.thdPercent() < 0.01);
    CHECK(r->harmonics.thdnPercent() < 0.05);  // the Hann display spectrum alone gives about 2.2 %
}

TEST_CASE("AUD-25 the RTA updates at least 20 times a second at any FFT size", "[engine][audit]") {
    // Before: a new spectrum every FFT x (1 - overlap) samples, so 64K at 50 % updated every 0.68 s.
    FaultRig rig;
    for (std::size_t n : {16384u, 65536u, 131072u}) {
        engine::SpectrumConfig sc;
        sc.channel = rig.ref;
        sc.fftSize = n;
        sc.overlap = 0.5;
        auto rta = rig.eng->addSpectrumEngine("RTA", sc);
        waitSeconds(static_cast<double>(n) / kFs + 0.5);  // first full window
        const auto s0 = rta->resultSequence();
        waitSeconds(2.0);
        const auto updates = rta->resultSequence() - s0;
        auto r = rta->result();
        REQUIRE(r);
        INFO("FFT " << n << ": " << updates << " updates in 2 s");
        CHECK(updates >= 40);
        CHECK(r->levelZ == Approx(-20.0).margin(1.0));  // pink noise at -20 dBFS: levels unchanged
        rig.eng->removeEngine(rta->id());
    }
}

namespace {
// 4-channel virtual device whose outputs come straight back on its inputs, generator routed to all four.
struct FourChannelRig {
    std::unique_ptr<engine::AudioEngine> eng;
    std::array<engine::ChannelId, 4> in{};
    int generator = 0;
    FourChannelRig() {
        auto fb = std::make_unique<audio::FileBackend>();
        fb->createLoopback("four", 4, kFs, [](float*, std::size_t, int) {});
        auto sys = std::make_unique<audio::AudioSystem>();
        sys->addBackend(std::move(fb));
        eng = std::make_unique<engine::AudioEngine>(std::move(sys));
        audio::StreamConfig c;
        c.deviceId = "loopback:four";
        c.sampleRate = kFs;
        c.bufferFrames = 256;
        std::string err;
        REQUIRE(eng->openOutput(c, &err));
        REQUIRE(eng->openInput(c, &err));
        for (int k = 0; k < 4; ++k) in[static_cast<std::size_t>(k)] = *eng->findChannel("loopback:four#" + std::to_string(k));
        engine::GeneratorSettings gs;
        gs.outputDeviceId = "loopback:four";
        gs.routes = {{0, 0.0, true}, {1, 0.0, true}, {2, -3.0, true}, {3, 0.0, true}};
        gs.signal.type = dsp::SignalType::PinkNoise;
        gs.signal.levelDbfs = -30.0;
        gs.fadeInMs = 20.0;
        generator = eng->addGenerator(gs);
    }
    // RMS of the last 0.2 s on each input
    std::array<double, 4> levels() const {
        std::array<double, 4> out{};
        for (std::size_t k = 0; k < 4; ++k) {
            std::vector<float> x;
            if (!eng->recentSamples(in[k], 9600, x)) continue;
            double ms = 0.0;
            for (float v : x) ms += static_cast<double>(v) * v;
            out[k] = dsp::meanSquareToDbfs(ms / static_cast<double>(x.size()) + 1e-30);
        }
        return out;
    }
};
}  // namespace

TEST_CASE("R3-F3 line check plays each output on its own, then restores the routing", "[engine][audit]") {
    FourChannelRig rig;
    engine::LineCheck lc(*rig.eng);
    std::string err;
    REQUIRE(lc.start(rig.generator, {0, 1, 2, 3}, 0.8, &err));
    for (int step = 0; step < 4; ++step) {
        // middle of the step: only this channel carries the noise
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(550);
        while (std::chrono::steady_clock::now() < until) {
            lc.tick();
            waitSeconds(0.02);
        }
        const auto st = lc.state();
        INFO("step " << step);
        REQUIRE(st.running);
        CHECK(st.channel == step);
        const auto lv = rig.levels();
        for (int k = 0; k < 4; ++k) {
            INFO("input " << k << ": " << lv[static_cast<std::size_t>(k)] << " dBFS");
            if (k == step) CHECK(lv[static_cast<std::size_t>(k)] > (k == 2 ? -38.0 : -35.0));  // its own trim is kept
            else CHECK(lv[static_cast<std::size_t>(k)] < -90.0);
        }
        const auto next = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        while (std::chrono::steady_clock::now() < next) {
            lc.tick();
            waitSeconds(0.02);
        }
    }
    for (int i = 0; i < 20 && lc.state().running; ++i) {
        lc.tick();
        waitSeconds(0.05);
    }
    const auto end = lc.state();
    CHECK_FALSE(end.running);
    CHECK(end.message.rfind("done", 0) == 0);
    CHECK_FALSE(rig.eng->generatorStatus(rig.generator).enabled);     // ends with the generator off
    CHECK(rig.eng->generatorSettings(rig.generator)->routes.size() == 4);  // original routing back

    // An emergency stop aborts the check and nothing restarts.
    REQUIRE(lc.start(rig.generator, {0, 1}, 5.0, &err));
    waitSeconds(0.3);
    rig.eng->emergencyStop();
    lc.tick();
    CHECK_FALSE(lc.state().running);
    CHECK(lc.state().message == "aborted: emergency stop");
    waitSeconds(0.3);
    for (double l : rig.levels()) CHECK(l < -90.0);
}

TEST_CASE("AUD-04/05 input loss: stale readings and an explicit gap in the SPL log", "[engine][audit]") {
    FaultRig rig;
    engine::SplMeterConfig sc;
    sc.channel = rig.meas;
    sc.logIntervalSeconds = 1.0;
    auto spl = rig.eng->addSplEngine("SPL", sc);
    auto recs = std::make_shared<std::vector<engine::SplIntervalRecord>>();
    auto mx = std::make_shared<std::mutex>();
    spl->setIntervalHandler([recs, mx](const engine::SplIntervalRecord& r) {
        std::lock_guard l(*mx);
        recs->push_back(r);
    });
    engine::TransferConfig tc;
    tc.reference = rig.ref;
    tc.measurement = rig.meas;
    auto tf = rig.eng->addTransferEngine("TF", tc);
    waitSeconds(3.3);
    CHECK_FALSE(spl->readings()->stale);
    rig.fb->setLoopbackPlugged("fault", false);
    waitSeconds(2.5);
    CHECK(spl->readings()->stale);
    CHECK_FALSE(spl->readings()->inputConnected);
    CHECK(tf->result()->stale);
    rig.fb->setLoopbackPlugged("fault", true);
    waitSeconds(4.0);
    CHECK_FALSE(spl->readings()->stale);
    std::lock_guard l(*mx);
    int starts = 0, ends = 0;
    double gap = 0.0, prev = -1.0;
    for (const auto& r : *recs) {
        using K = engine::SplIntervalRecord::Kind;
        if (r.kind == K::GapStart) {
            ++starts;
            prev = -1.0;
        } else if (r.kind == K::GapEnd) {
            ++ends;
            gap = r.gapSeconds;
        } else {
            CHECK(r.interval.seconds <= 1.0 + 1e-6);
            if (prev >= 0.0) CHECK(r.endTimeSeconds - prev < 1.3);  // no interval silently spans the outage
            prev = r.endTimeSeconds;
        }
    }
    CHECK(starts == 1);
    CHECK(ends == 1);
    CHECK(gap == Approx(2.5).margin(0.7));
}

TEST_CASE("AUD-06 drift between two device clocks is measured and compensated", "[engine][audit]") {
    const double ppm = 50.0;
    auto owned = std::make_unique<audio::FileBackend>();
    auto* fb = owned.get();
    auto bridge = std::make_shared<audio::SpscRingBuffer<float>>(1u << 18);
    {
        std::vector<float> z(2400, 0.0f);
        bridge->write(z.data(), z.size());
    }
    fb->createLoopback("A", 2, kFs, [bridge](float* b, std::size_t frames, int) {
        std::vector<float> tmp(frames);
        for (std::size_t i = 0; i < frames; ++i) tmp[i] = b[i * 2];
        bridge->write(tmp.data(), frames);
    });
    // Device B samples the same continuous signal with its own clock: windowed-sinc fractional resampling.
    struct State {
        std::vector<float> hist;
        std::int64_t base = 0;
        double pos = 32.0, step = 1.0;
    };
    auto st = std::make_shared<State>();
    st->step = 1.0 / (1.0 + ppm * 1e-6);
    fb->createLoopback("B", 2, kFs, [bridge, st](float* b, std::size_t frames, int) {
        for (std::size_t i = 0; i < frames; ++i) {
            const auto ip = static_cast<std::int64_t>(std::floor(st->pos));
            const std::int64_t need = ip + 33 - st->base;
            while (static_cast<std::int64_t>(st->hist.size()) < need) {
                float v = 0.0f;
                if (bridge->read(&v, 1) == 0) break;
                st->hist.push_back(v);
            }
            double y = 0.0;
            if (static_cast<std::int64_t>(st->hist.size()) >= need) {
                const double frac = st->pos - static_cast<double>(ip);
                for (int j = 0; j < 64; ++j) {
                    const double xx = static_cast<double>(j - 31) - frac;
                    const double r = xx / 32.0;
                    const double w = std::abs(r) >= 1.0 ? 0.0 : 0.5 * (1.0 + std::cos(dsp::kPi * r));
                    const double s = xx == 0.0 ? 1.0 : std::sin(dsp::kPi * 0.95 * xx) / (dsp::kPi * 0.95 * xx);
                    y += 0.95 * s * w * st->hist[static_cast<std::size_t>(ip - 31 + j - st->base)];
                }
                st->pos += st->step;
            }
            b[i * 2] = static_cast<float>(0.5 * y);
            b[i * 2 + 1] = 0.0f;
            const std::int64_t keep = static_cast<std::int64_t>(std::floor(st->pos)) - 40 - st->base;
            if (keep > 4096) {
                st->hist.erase(st->hist.begin(), st->hist.begin() + keep);
                st->base += keep;
            }
        }
    });
    fb->setLoopbackClockPpm("B", ppm);
    auto sys = std::make_unique<audio::AudioSystem>();
    sys->addBackend(std::move(owned));
    engine::AudioEngine eng(std::move(sys));
    std::string err;
    for (const char* dev : {"loopback:A", "loopback:B"}) {
        audio::StreamConfig c;
        c.deviceId = dev;
        c.sampleRate = kFs;
        c.bufferFrames = 256;
        REQUIRE(eng.openOutput(c, &err));
        REQUIRE(eng.openInput(c, &err));
    }
    engine::GeneratorSettings gs;
    gs.outputDeviceId = "loopback:A";
    gs.routes = {{0, 0.0, true}};
    gs.signal.type = dsp::SignalType::PinkNoise;
    gs.signal.levelDbfs = -20.0;
    const int g = eng.addGenerator(gs);
    REQUIRE(eng.enableGenerator(g, &err));
    engine::TransferConfig tc;
    tc.reference = *eng.findChannel("loopback:A#0");
    tc.measurement = *eng.findChannel("loopback:B#0");
    auto tf = eng.addTransferEngine("x", tc);
    waitSeconds(2.0);
    tf->findDelay();
    waitSeconds(14.0);
    auto r = tf->result();
    REQUIRE(r);
    CHECK(r->crossClock);
    CHECK(r->driftCompensated);
    CHECK(r->driftPpm == Approx(ppm).margin(2.0));
    // Without compensation 5-10 kHz reads several dB low with coherence < 0.6 within seconds at this drift.
    CHECK(medianIn(r->freq, r->magnitudeDb, 5000, 10000) == Approx(-6.02).margin(0.3));
    CHECK(medianIn(r->freq, r->coherence, 5000, 10000) > 0.97);
}