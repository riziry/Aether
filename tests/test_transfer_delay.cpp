// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_util.hpp"

#include "aether/dsp/averaging.hpp"
#include "aether/dsp/delay.hpp"
#include "aether/dsp/transfer.hpp"

#include <catch_amalgamated.hpp>

using namespace aether;
using Catch::Approx;

namespace {
constexpr double kFs = 48000.0;

// System under test: 2nd-order Butterworth low-pass at 1 kHz followed by an integer delay.
struct System {
    dsp::BiquadCascade filter = dsp::butterworthLowpass(2, 1000.0, kFs);
    std::size_t delay = 37;
    std::vector<double> run(const std::vector<double>& x) {
        filter.reset();
        std::vector<double> y(x.size(), 0.0);
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double v = filter.process(x[i]);
            if (i + delay < y.size()) y[i + delay] = v;
        }
        return y;
    }
};

// Feeds 50%-overlapped frames with the reference delayed by `compensation` samples.
void feed(dsp::TransferAccumulator& acc, const std::vector<float>& x, const std::vector<float>& y, std::size_t comp) {
    const std::size_t n = acc.fftSize();
    for (std::size_t end = n + comp; end <= y.size(); end += n / 2) acc.addFrame(x.data() + end - n - comp, y.data() + end - n);
}
}  // namespace

TEST_CASE("H1 transfer function of a known system with delay compensation", "[transfer]") {
    System sys;
    auto x = test::whiteNoise(48000 * 8, 21, 0.2);
    auto y = sys.run(x);
    auto xf = test::toFloat(x), yf = test::toFloat(y);
    dsp::TransferAccumulator acc;
    acc.configure(8192, dsp::WindowType::Hann, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
    feed(acc, xf, yf, sys.delay);
    dsp::TransferSpectra s;
    acc.appendSpectra(1, acc.bins(), kFs, s);
    dsp::TransferCurves c;
    dsp::deriveTransfer(s, {}, c);
    for (double f : {100.0, 500.0, 1000.0, 2000.0, 4000.0}) {
        const auto i = static_cast<std::size_t>(std::lround(f / (kFs / 8192.0))) - 1;
        const auto ref = sys.filter.response(c.freq[i], kFs);
        INFO("f = " << c.freq[i]);
        CHECK(c.magnitudeDb[i] == Approx(dsp::amplitudeToDb(std::abs(ref))).margin(0.05));
        CHECK(c.phaseDeg[i] == Approx(dsp::radToDeg(std::arg(ref))).margin(0.5));
        CHECK(c.coherence[i] > 0.999);
    }
}

TEST_CASE("Uncompensated delay gives a negative phase slope and positive group delay", "[transfer]") {
    auto x = test::whiteNoise(48000 * 4, 5, 0.2);
    std::vector<double> y(x.size(), 0.0);
    const std::size_t d = 48;  // 1 ms
    for (std::size_t i = 0; i + d < x.size(); ++i) y[i + d] = x[i];
    auto xf = test::toFloat(x), yf = test::toFloat(y);
    dsp::TransferAccumulator acc;
    acc.configure(16384, dsp::WindowType::Hann, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
    feed(acc, xf, yf, 0);
    dsp::TransferSpectra s;
    acc.appendSpectra(1, acc.bins(), kFs, s);
    dsp::TransferCurves c;
    dsp::deriveTransfer(s, {}, c);
    const std::size_t i = 300;  // ~879 Hz
    const double expected = dsp::radToDeg(dsp::wrapPhase(-dsp::kTwoPi * c.freq[i] * 0.001));
    CHECK(c.phaseDeg[i] == Approx(expected).margin(1.0));
    // Per-bin group delay is a difference of neighbouring phases and therefore noisy; average a band.
    auto meanGd = [&](std::size_t a, std::size_t b) {
        double s2 = 0.0;
        for (std::size_t k = a; k < b; ++k) s2 += c.groupDelayMs[k];
        return s2 / static_cast<double>(b - a);
    };
    CHECK(meanGd(100, 2000) == Approx(1.0).margin(0.005));
    // Fractional compensation through deriveTransfer removes it again.
    dsp::TransferDeriveOptions o;
    o.extraDelaySeconds = 0.001;
    dsp::deriveTransfer(s, o, c);
    CHECK(c.phaseDeg[i] == Approx(0.0).margin(1.0));
    CHECK(meanGd(100, 2000) == Approx(0.0).margin(0.005));
    // Smoothing the spectra makes the per-point group delay usable.
    o.smoothingFraction = 6.0;
    dsp::deriveTransfer(s, o, c);
    CHECK(c.groupDelayMs[i] == Approx(0.0).margin(0.01));
}

TEST_CASE("Coherence reflects measurement noise", "[transfer]") {
    System sys;
    sys.delay = 0;
    auto x = test::whiteNoise(48000 * 20, 9, 0.2);
    auto y = sys.run(x);
    auto n = test::whiteNoise(x.size(), 77, 0.02);  // noise 20 dB below the input
    for (std::size_t i = 0; i < y.size(); ++i) y[i] += n[i];
    auto xf = test::toFloat(x), yf = test::toFloat(y);
    dsp::TransferAccumulator acc;
    acc.configure(4096, dsp::WindowType::Hann, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
    feed(acc, xf, yf, 0);
    dsp::TransferSpectra s;
    acc.appendSpectra(1, acc.bins(), kFs, s);
    dsp::TransferCurves c;
    dsp::deriveTransfer(s, {}, c);
    const double df = kFs / 4096.0;
    for (double f : {200.0, 3000.0, 8000.0}) {
        const auto i = static_cast<std::size_t>(std::lround(f / df)) - 1;
        const double g2 = std::norm(sys.filter.response(c.freq[i], kFs));
        const double snr = g2 * 0.04 / 0.0004;
        INFO("f = " << f);
        CHECK(c.coherence[i] == Approx(snr / (1.0 + snr)).margin(0.03));
        // H1 is unbiased by output noise (variance grows as coherence falls, so only check where SNR > 1)
        if (snr > 1.0) CHECK(c.magnitudeDb[i] == Approx(dsp::powerToDb(g2)).margin(0.5));
    }
}

TEST_CASE("Multi-time-window layout and estimate", "[transfer]") {
    auto w = dsp::designMultiTimeWindows(kFs);
    REQUIRE(w.size() >= 6);
    CHECK(w.front().fftSize == 32768);
    CHECK(w.back().fftSize == 128);
    for (std::size_t i = 1; i < w.size(); ++i) CHECK(w[i].fLo == Approx(w[i - 1].fHi));
    // Same system through all windows
    System sys;
    sys.delay = 0;
    auto x = test::whiteNoise(48000 * 6, 13, 0.2);
    auto y = sys.run(x);
    auto xf = test::toFloat(x), yf = test::toFloat(y);
    dsp::TransferSpectra s;
    for (const auto& win : w) {
        dsp::TransferAccumulator acc;
        acc.configure(win.fftSize, dsp::WindowType::Hann, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
        feed(acc, xf, yf, 0);
        acc.appendSpectra(win.kLo, win.kHi, kFs, s);
    }
    for (std::size_t i = 1; i < s.freq.size(); ++i) CHECK(s.freq[i] > s.freq[i - 1]);
    dsp::TransferCurves c;
    dsp::deriveTransfer(s, {}, c);
    for (std::size_t i = 0; i < c.freq.size(); ++i) {
        if (c.freq[i] < 30.0 || c.freq[i] > 12000.0) continue;
        const double ref = dsp::amplitudeToDb(std::abs(sys.filter.response(c.freq[i], kFs)));
        if (ref < -40.0) continue;
        INFO("f = " << c.freq[i]);
        CHECK(c.magnitudeDb[i] == Approx(ref).margin(0.15));
    }
}

TEST_CASE("Polar averaging gives the same answer for a noiseless LTI system", "[transfer]") {
    System sys;
    auto x = test::whiteNoise(48000 * 4, 4, 0.2);
    auto y = sys.run(x);
    auto xf = test::toFloat(x), yf = test::toFloat(y);
    dsp::TransferAccumulator acc;
    acc.configure(8192, dsp::WindowType::Hann, dsp::AverageMode::Fifo, 8, 1.0, dsp::TfAveraging::Polar);
    feed(acc, xf, yf, sys.delay);
    dsp::TransferSpectra s;
    acc.appendSpectra(1, acc.bins(), kFs, s);
    REQUIRE(s.polar);
    dsp::TransferCurves c;
    dsp::deriveTransfer(s, {}, c);
    const std::size_t i = 170;
    CHECK(c.magnitudeDb[i] == Approx(dsp::amplitudeToDb(std::abs(sys.filter.response(c.freq[i], kFs)))).margin(0.1));
}

TEST_CASE("Live impulse response peaks at the system delay", "[transfer]") {
    auto x = test::whiteNoise(48000 * 4, 8, 0.2);
    std::vector<double> y(x.size(), 0.0);
    for (std::size_t i = 0; i + 100 < x.size(); ++i) y[i + 100] = 0.5 * x[i];
    auto xf = test::toFloat(x), yf = test::toFloat(y);
    dsp::TransferAccumulator acc;
    acc.configure(16384, dsp::WindowType::Hann, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
    feed(acc, xf, yf, 0);
    dsp::TransferSpectra s;
    acc.appendSpectra(0, acc.bins(), kFs, s);
    auto ir = dsp::impulseFromSpectra(s.gxy, s.gxx, 16384, kFs);
    const auto pk = std::distance(ir.begin(), std::max_element(ir.begin(), ir.end()));
    CHECK(pk == 8192 + 100);
    CHECK(ir[static_cast<std::size_t>(pk)] == Approx(0.5).margin(0.02));
}

TEST_CASE("Delay finder: fractional, negative and inverted delays", "[delay]") {
    auto x = test::whiteNoise(65536, 31, 0.2);
    for (double d : {123.4, -57.75, 2400.0}) {
        auto y = test::fractionalDelay(x, d);
        auto n = test::whiteNoise(x.size(), 99, 0.02);
        for (std::size_t i = 0; i < y.size(); ++i) y[i] += n[i];
        auto est = dsp::findDelay(std::span<const double>(x), std::span<const double>(y), kFs);
        INFO("delay " << d);
        REQUIRE(est.valid);
        CHECK(est.delaySamples == Approx(d).margin(0.15));
        CHECK(est.confidence > 0.8);
        CHECK_FALSE(est.inverted);
    }
    auto y = test::fractionalDelay(x, 10.0);
    for (auto& v : y) v = -v;
    auto est = dsp::findDelay(std::span<const double>(x), std::span<const double>(y), kFs);
    CHECK(est.inverted);
    CHECK(est.delaySamples == Approx(10.0).margin(0.1));
    // Uncorrelated signals give no confident estimate
    auto z = test::whiteNoise(x.size(), 1234, 0.2);
    auto none = dsp::findDelay(std::span<const double>(x), std::span<const double>(z), kFs);
    CHECK(none.confidence < 0.3);
}

TEST_CASE("Spectral averager modes", "[averaging]") {
    dsp::SpectralAverager<double> a;
    a.configure(1, dsp::AverageMode::Fifo, 4);
    for (double v : {1.0, 2.0, 3.0, 4.0, 5.0, 6.0}) a.add(std::span<const double>(&v, 1));
    double out = 0.0;
    a.average(std::span<double>(&out, 1));
    CHECK(out == Approx(4.5));
    CHECK(a.frames() == 4);

    a.configure(1, dsp::AverageMode::Infinite);
    for (double v : {1.0, 2.0, 3.0}) a.add(std::span<const double>(&v, 1));
    a.average(std::span<double>(&out, 1));
    CHECK(out == Approx(2.0));

    a.configure(1, dsp::AverageMode::Exponential, 1, 0.1);
    for (int i = 0; i < 200; ++i) {
        const double v = 10.0;
        a.add(std::span<const double>(&v, 1));
    }
    a.average(std::span<double>(&out, 1));
    CHECK(out == Approx(10.0));

    // Blocked FIFO: 1000 frames requested, memory-limited to <= 64 slots
    dsp::SpectralAverager<double> b;
    b.configure(1, dsp::AverageMode::Fifo, 1000, 1.0, 64);
    for (int i = 1; i <= 3000; ++i) {
        const double v = i;
        b.add(std::span<const double>(&v, 1));
    }
    b.average(std::span<double>(&out, 1));
    CHECK(out == Approx(2500.5).epsilon(0.02));  // mean of the last ~1000 frames
}

TEST_CASE("Trace averaging types", "[averaging]") {
    using P = dsp::ResponsePoint;
    const P a{1.0, 0.0, 1.0}, b{0.0, 0.0, 1.0};
    const P pts1[] = {a, b};
    CHECK(dsp::averageResponses(pts1, dsp::TraceAverageType::Power).magnitude == Approx(std::sqrt(0.5)));
    CHECK(dsp::averageResponses(pts1, dsp::TraceAverageType::Linear).magnitude == Approx(0.5));
    const P c{1.0, 0.0, 1.0}, d{1.0, dsp::kPi, 1.0};
    const P pts2[] = {c, d};
    CHECK(dsp::averageResponses(pts2, dsp::TraceAverageType::Vector).magnitude == Approx(0.0).margin(1e-12));
    const P e{1.0, 0.0, 1.0}, f{1.0, dsp::kPi / 2.0, 1.0};
    const P pts3[] = {e, f};
    const auto polar = dsp::averageResponses(pts3, dsp::TraceAverageType::Polar);
    CHECK(polar.magnitude == Approx(1.0));
    CHECK(polar.phase == Approx(dsp::kPi / 4.0));
    const P g{1.0, 0.0, 0.9}, h{0.01, 0.0, 0.9};
    const P pts4[] = {g, h};
    CHECK(dsp::averageResponses(pts4, dsp::TraceAverageType::Polar).magnitude == Approx(0.1));
    // coherence weighting favours the coherent input
    const P hi{1.0, 0.0, 0.99}, lo{0.1, 0.0, 0.5};
    const P pts5[] = {hi, lo};
    const auto cw = dsp::averageResponses(pts5, dsp::TraceAverageType::CoherenceWeighted);
    CHECK(dsp::amplitudeToDb(cw.magnitude) > -1.0);
}
