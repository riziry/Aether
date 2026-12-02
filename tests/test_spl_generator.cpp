// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_util.hpp"

#include "aether/dsp/generator.hpp"
#include "aether/dsp/octave.hpp"
#include "aether/dsp/resample.hpp"
#include "aether/dsp/spectrum.hpp"
#include "aether/dsp/spl.hpp"

#include <catch_amalgamated.hpp>

using namespace aether;
using Catch::Approx;

namespace {
constexpr double kFs = 48000.0;

dsp::SplMeter makeMeter(double offset, int window = 60) {
    dsp::SplMeter m;
    dsp::SplConfig c;
    c.sampleRate = kFs;
    c.calibrationOffsetDb = offset;
    c.leqWindowSeconds = window;
    m.configure(c);
    return m;
}

void feedSine(dsp::SplMeter& m, double seconds, double amp, double f = 1000.0) {
    const auto n = static_cast<std::size_t>(seconds * kFs);
    std::vector<float> x(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = static_cast<float>(amp * std::sin(dsp::kTwoPi * f * static_cast<double>(i) / kFs));
    m.process(x.data(), n);
}

void feedSilence(dsp::SplMeter& m, double seconds) {
    std::vector<float> x(static_cast<std::size_t>(seconds * kFs), 0.0f);
    m.process(x.data(), x.size());
}

// Octave band powers of a long signal (Welch, Hann, 50% overlap)
std::vector<double> octavePowers(const std::vector<float>& x, std::vector<dsp::Band>& bands) {
    const std::size_t n = 16384;
    dsp::FrameSpectrum spec(n, dsp::WindowType::Hann);
    std::vector<double> p(spec.bins()), acc(spec.bins(), 0.0);
    std::size_t frames = 0;
    for (std::size_t s = 0; s + n <= x.size(); s += n / 2, ++frames) {
        spec.power(x.data() + s, p.data());
        for (std::size_t k = 0; k < p.size(); ++k) acc[k] += p[k];
    }
    for (auto& v : acc) v /= static_cast<double>(frames);
    bands = dsp::makeFractionalOctaveBands(1, 60.0, 16500.0);
    dsp::BandAggregator agg;
    agg.configureUniform(bands, kFs / static_cast<double>(n), spec.bins());
    std::vector<double> out(bands.size());
    agg.apply(acc, out);
    return out;
}
}  // namespace

TEST_CASE("Calibrated sine reads the expected SPL", "[spl]") {
    auto m = makeMeter(114.0);  // -20 dBFS <-> 94 dB SPL
    feedSine(m, 3.0, dsp::dbToAmplitude(-20.0));
    const auto l = m.levels();
    CHECK(l.laf == Approx(94.0).margin(0.1));
    CHECK(l.las == Approx(94.0).margin(0.1));
    CHECK(l.lzf == Approx(94.0).margin(0.05));
    CHECK(l.lcf == Approx(94.0).margin(0.1));
    CHECK(l.laeq == Approx(94.0).margin(0.05));
    CHECK(l.lzpk == Approx(97.01).margin(0.05));
    CHECK(l.cMinusA == Approx(0.0).margin(0.1));
    REQUIRE(l.octaveLeq.size() == 10);
    CHECK(l.octaveLeq[5] == Approx(94.0).margin(0.1));  // 1 kHz band
    CHECK(l.octaveLeq[3] < 60.0);                       // 250 Hz band rejects 1 kHz
}

TEST_CASE("Fast and slow time weighting decay rates", "[spl]") {
    auto m = makeMeter(0.0);
    feedSine(m, 3.0, 0.5);
    const double f0 = m.levels().laf, s0 = m.levels().las;
    feedSilence(m, 0.5);
    const double f1 = m.levels().laf, s1 = m.levels().las;
    // exponential decay: 10*log10(e)/tau dB per second -> 34.7 dB/s (F) and 4.34 dB/s (S)
    CHECK((f0 - f1) / 0.5 == Approx(34.74).margin(0.3));
    CHECK((s0 - s1) / 0.5 == Approx(4.343).margin(0.05));
}

TEST_CASE("Leq, Ln statistics and interval logging", "[spl]") {
    auto m = makeMeter(100.0, 20);
    const double a = dsp::dbToAmplitude(-10.0);  // 90 dB
    feedSine(m, 10.0, a);
    feedSilence(m, 10.0);
    auto l = m.levels();
    CHECK(l.lzeq == Approx(90.0 - 3.0103).margin(0.05));  // 20 s window, half of it silent
    CHECK(l.lzeqTotal == Approx(90.0 - 3.0103).margin(0.05));
    auto iv = m.takeInterval();
    CHECK(iv.seconds == Approx(20.0).margin(1e-6));
    CHECK(iv.lzeq == Approx(90.0 - 3.0103).margin(0.05));
    feedSine(m, 4.0, a);
    iv = m.takeInterval();
    CHECK(iv.seconds == Approx(4.0).margin(1e-6));
    CHECK(iv.laeq == Approx(90.0).margin(0.1));

    auto s = makeMeter(100.0);
    feedSine(s, 4.0, dsp::dbToAmplitude(-20.0));  // 80 dB, 20 %
    feedSine(s, 8.0, dsp::dbToAmplitude(-30.0));  // 70 dB, 40 %
    feedSine(s, 8.0, dsp::dbToAmplitude(-40.0));  // 60 dB, 40 %
    l = s.levels();
    CHECK(l.l10 == Approx(80.0).margin(0.2));
    CHECK(l.l50 == Approx(70.0).margin(0.2));
    CHECK(l.l90 == Approx(60.0).margin(0.2));
    CHECK(l.lafMax == Approx(80.0).margin(0.1));
}

TEST_CASE("Noise dose follows OSHA and NIOSH exchange rates", "[spl]") {
    CHECK(dsp::SplMeter::oshaDoseIncrement(90.0, 28800.0) == Approx(1.0));
    CHECK(dsp::SplMeter::oshaDoseIncrement(95.0, 14400.0) == Approx(1.0));
    CHECK(dsp::SplMeter::oshaDoseIncrement(79.0, 28800.0) == 0.0);
    CHECK(dsp::SplMeter::nioshDoseIncrement(85.0, 28800.0) == Approx(1.0));
    CHECK(dsp::SplMeter::nioshDoseIncrement(88.0, 14400.0) == Approx(1.0));
    CHECK(dsp::SplMeter::oshaTwa(100.0) == Approx(90.0));
    CHECK(dsp::SplMeter::oshaTwa(50.0) == Approx(85.0).margin(0.01));
    CHECK(dsp::SplMeter::nioshTwa(50.0) == Approx(85.0 - 3.0103).margin(0.001));
    auto m = makeMeter(120.0);
    feedSine(m, 60.0, dsp::dbToAmplitude(-20.0));  // 100 dBA for one minute
    const auto l = m.levels();
    CHECK(l.oshaDosePercent == Approx(100.0 * 60.0 / 7200.0).epsilon(0.02));
    CHECK(l.nioshDosePercent == Approx(100.0 * 60.0 / 900.0).epsilon(0.02));
}

TEST_CASE("Sine generator level and frequency", "[generator]") {
    dsp::SignalSpec s;
    s.type = dsp::SignalType::Sine;
    s.frequency = 997.0;
    s.levelDbfs = -10.0;
    auto src = dsp::makeSignalSource(s, kFs, 0);
    std::vector<float> x(48000);
    src->render(x.data(), x.size());
    double ms = 0.0;
    for (float v : x) ms += static_cast<double>(v) * v;
    CHECK(dsp::meanSquareToDbfs(ms / static_cast<double>(x.size())) == Approx(-10.0).margin(0.01));
}

TEST_CASE("Noise generators have the right spectrum and level", "[generator]") {
    for (auto type : {dsp::SignalType::PinkNoise, dsp::SignalType::WhiteNoise, dsp::SignalType::PseudoRandomPink}) {
        dsp::SignalSpec s;
        s.type = type;
        s.levelDbfs = -20.0;
        s.periodLog2 = 16;
        auto src = dsp::makeSignalSource(s, kFs, 1);
        std::vector<float> x(static_cast<std::size_t>(kFs * 30.0));
        src->render(x.data(), x.size());
        double ms = 0.0;
        for (float v : x) ms += static_cast<double>(v) * v;
        INFO(dsp::signalTypeName(type));
        CHECK(dsp::meanSquareToDbfs(ms / static_cast<double>(x.size())) == Approx(-20.0).margin(0.25));
        std::vector<dsp::Band> bands;
        auto p = octavePowers(x, bands);
        const double slope = type == dsp::SignalType::WhiteNoise ? 3.0 : 0.0;  // per octave band
        const double ref = dsp::powerToDb(p[4]);                               // 1 kHz band
        for (std::size_t b = 0; b < p.size(); ++b) {
            const double expected = ref + slope * (static_cast<double>(b) - 4.0);
            INFO("band " << bands[b].nominal);
            CHECK(dsp::powerToDb(p[b]) == Approx(expected).margin(0.6));
        }
    }
}

TEST_CASE("Slope filter approximates a constant dB/octave slope", "[generator]") {
    for (double slope : {-3.0, -1.5, -6.0, 2.0}) {
        dsp::SlopeFilter f;
        f.design(slope, 10.0, kFs);
        for (double fr = 40.0; fr <= 16000.0; fr *= 1.25) {
            const double got = dsp::amplitudeToDb(std::abs(f.response(fr, kFs)));
            const double want = slope * std::log2(fr / 1000.0);
            INFO("slope " << slope << " f " << fr);
            CHECK(got == Approx(want).margin(0.35));
        }
    }
}

TEST_CASE("Periodic generators repeat exactly", "[generator]") {
    dsp::SignalSpec s;
    s.type = dsp::SignalType::PseudoRandomWhite;
    s.periodLog2 = 12;
    auto src = dsp::makeSignalSource(s, kFs, 3);
    std::vector<float> x(4096 * 3);
    src->render(x.data(), x.size());
    for (std::size_t i = 0; i < 4096; ++i) CHECK(x[i] == x[i + 8192]);
    // different channel seeds decorrelate (multi-mono)
    auto other = dsp::makeSignalSource(s, kFs, 4);
    std::vector<float> y(4096);
    other->render(y.data(), y.size());
    double c = 0.0, a = 0.0, b = 0.0;
    for (std::size_t i = 0; i < 4096; ++i) {
        c += static_cast<double>(x[i]) * y[i];
        a += static_cast<double>(x[i]) * x[i];
        b += static_cast<double>(y[i]) * y[i];
    }
    CHECK(std::abs(c / std::sqrt(a * b)) < 0.1);
}

TEST_CASE("Sweep generator plays once or loops", "[generator]") {
    dsp::SignalSpec s;
    s.type = dsp::SignalType::LogSweep;
    s.sweepSeconds = 0.5;
    s.sweepSilenceSeconds = 0.1;
    s.loop = false;
    auto src = dsp::makeSignalSource(s, kFs, 0);
    std::vector<float> x(static_cast<std::size_t>(kFs));
    src->render(x.data(), x.size());
    CHECK(src->finished());
    CHECK(x.back() == 0.0f);
    CHECK(dsp::signalTypeFromName("pink sweep") == dsp::SignalType::LogSweep);
}

TEST_CASE("Resampler preserves frequency and level", "[resample]") {
    std::vector<float> x(44100 * 2);
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = static_cast<float>(0.5 * std::sin(dsp::kTwoPi * 1000.0 * static_cast<double>(i) / 44100.0));
    const auto y = dsp::resample(x, 44100.0, 48000.0);
    CHECK(y.size() == 96000);
    double err = 0.0;
    for (std::size_t i = 2000; i + 2000 < y.size(); ++i) {
        const double ref = 0.5 * std::sin(dsp::kTwoPi * 1000.0 * static_cast<double>(i) / 48000.0);
        err = std::max(err, std::abs(static_cast<double>(y[i]) - ref));
    }
    CHECK(err < 1e-4);
}
