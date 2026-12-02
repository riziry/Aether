// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_util.hpp"

#include "aether/dsp/octave.hpp"
#include "aether/dsp/smoothing.hpp"
#include "aether/dsp/spectrum.hpp"
#include "aether/dsp/window.hpp"

#include <catch_amalgamated.hpp>

using namespace aether;
using Catch::Approx;

TEST_CASE("FFT backends agree and round-trip", "[fft]") {
    for (std::size_t n : {16u, 1024u, 32768u}) {
        auto x = test::whiteNoise(n, 7);
        std::vector<dsp::Complex> a(n / 2 + 1), b(n / 2 + 1);
        auto kiss = dsp::findFftBackend("kissfft")->createReal(n);
        auto native = dsp::findFftBackend("native")->createReal(n);
        kiss->forward(x.data(), a.data());
        native->forward(x.data(), b.data());
        double maxDiff = 0.0, maxMag = 0.0;
        for (std::size_t k = 0; k < a.size(); ++k) {
            maxDiff = std::max(maxDiff, std::abs(a[k] - b[k]));
            maxMag = std::max(maxMag, std::abs(a[k]));
        }
        CHECK(maxDiff < 1e-12 * maxMag * static_cast<double>(n));
        std::vector<double> y(n);
        for (auto* plan : {kiss.get(), native.get()}) {
            plan->inverse(a.data(), y.data());
            double err = 0.0;
            for (std::size_t i = 0; i < n; ++i) err = std::max(err, std::abs(y[i] - x[i]));
            CHECK(err < 1e-12);
        }
    }
}

TEST_CASE("FFT of a unit impulse and of a cosine", "[fft]") {
    const std::size_t n = 64;
    std::vector<double> x(n, 0.0);
    x[0] = 1.0;
    std::vector<dsp::Complex> X(n / 2 + 1);
    dsp::makeRealFft(n)->forward(x.data(), X.data());
    for (const auto& v : X) CHECK(std::abs(v - dsp::Complex(1.0, 0.0)) < 1e-14);
    // cos at bin 5 -> X[5] = N/2
    for (std::size_t i = 0; i < n; ++i) x[i] = std::cos(dsp::kTwoPi * 5.0 * static_cast<double>(i) / static_cast<double>(n));
    dsp::makeRealFft(n)->forward(x.data(), X.data());
    CHECK(X[5].real() == Approx(32.0).margin(1e-12));
    CHECK(std::abs(X[4]) < 1e-12);
}

TEST_CASE("Complex FFT backends agree", "[fft]") {
    const std::size_t n = 4096;
    dsp::Random r(3);
    std::vector<dsp::Complex> x(n), a(n), b(n);
    for (auto& v : x) v = {r.gaussian(), r.gaussian()};
    dsp::findFftBackend("kissfft")->createComplex(n)->forward(x.data(), a.data());
    dsp::findFftBackend("native")->createComplex(n)->forward(x.data(), b.data());
    double d = 0.0;
    for (std::size_t i = 0; i < n; ++i) d = std::max(d, std::abs(a[i] - b[i]));
    CHECK(d < 1e-9);
}

TEST_CASE("Window properties match published values", "[window]") {
    const std::size_t n = 65536;
    auto props = [&](dsp::WindowType t) {
        auto w = dsp::makeWindow(t, n);
        return dsp::windowProperties(w);
    };
    CHECK(props(dsp::WindowType::Rectangular).enbwBins == Approx(1.0));
    CHECK(props(dsp::WindowType::Hann).enbwBins == Approx(1.5).epsilon(1e-6));
    CHECK(props(dsp::WindowType::Hann).coherentGain == Approx(0.5).epsilon(1e-6));
    CHECK(props(dsp::WindowType::Hamming).enbwBins == Approx(1.3628).epsilon(1e-4));
    CHECK(props(dsp::WindowType::Blackman).enbwBins == Approx(1.7268).epsilon(1e-4));
    CHECK(props(dsp::WindowType::BlackmanHarris).enbwBins == Approx(2.0044).epsilon(1e-4));
    CHECK(props(dsp::WindowType::FlatTop).coherentGain == Approx(0.21557895).epsilon(1e-6));
    CHECK(dsp::windowFromName("hanning") == dsp::WindowType::Hann);
    CHECK(dsp::windowFromName("Blackman-Harris") == dsp::WindowType::BlackmanHarris);
}

TEST_CASE("Full-scale sine reads 0 dBFS and noise obeys Parseval", "[spectrum]") {
    const double fs = 48000.0;
    const std::size_t n = 8192;
    dsp::FrameSpectrum spec(n, dsp::WindowType::Hann);
    std::vector<double> p(spec.bins());
    // bin-centred sine, amplitude 1 -> 0 dBFS line level
    auto x = test::sine(n, 100.0 * fs / static_cast<double>(n), fs, 1.0);
    spec.power(x.data(), p.data());
    CHECK(dsp::meanSquareToDbfs(p[100] * spec.sineCorrection()) == Approx(0.0).margin(0.001));
    double total = 0.0;
    for (double v : p) total += v;
    CHECK(dsp::meanSquareToDbfs(total) == Approx(0.0).margin(0.01));

    // flat-top keeps the amplitude for an off-bin tone
    dsp::FrameSpectrum ft(n, dsp::WindowType::FlatTop);
    auto y = test::sine(n, 100.5 * fs / static_cast<double>(n), fs, 0.5);  // worst case: half a bin off
    ft.power(y.data(), p.data());
    const double peak = *std::max_element(p.begin(), p.end());
    CHECK(dsp::meanSquareToDbfs(peak * ft.sineCorrection()) == Approx(dsp::amplitudeToDb(0.5)).margin(0.02));

    // Parseval for noise: sum of bin powers ~ mean square
    auto noise = test::whiteNoise(n, 11, 0.25);
    spec.power(noise.data(), p.data());
    total = 0.0;
    for (double v : p) total += v;
    CHECK(total == Approx(test::meanSquare(noise)).epsilon(0.08));
}

TEST_CASE("Harmonic distortion analysis", "[spectrum]") {
    const double fs = 48000.0;
    const std::size_t n = 32768;
    std::vector<double> x(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / fs;
        x[i] = 0.5 * std::sin(dsp::kTwoPi * 1000.0 * t) + 0.005 * std::sin(dsp::kTwoPi * 2000.0 * t) +
               0.0025 * std::sin(dsp::kTwoPi * 3000.0 * t);
    }
    dsp::FrameSpectrum spec(n, dsp::WindowType::BlackmanHarris);
    std::vector<double> p(spec.bins());
    spec.power(x.data(), p.data());
    const auto h = dsp::analyzeHarmonics(p, fs, dsp::WindowType::BlackmanHarris);
    REQUIRE(h.valid);
    CHECK(h.fundamentalHz == Approx(1000.0).margin(0.5));
    CHECK(h.thdPercent() == Approx(100.0 * std::sqrt(0.01 * 0.01 + 0.005 * 0.005)).epsilon(0.01));
    CHECK(h.harmonicDbRel[0] == Approx(-40.0).margin(0.05));
    CHECK(h.harmonicDbRel[1] == Approx(-46.02).margin(0.05));
}

TEST_CASE("Fractional-octave bands follow IEC 61260-1", "[octave]") {
    auto oct = dsp::makeFractionalOctaveBands(1, 31.0, 16500.0);
    REQUIRE(oct.size() == 10);
    CHECK(oct.front().nominal == Approx(31.5));
    CHECK(oct[5].center == Approx(1000.0));
    CHECK(oct.back().nominal == Approx(16000.0));
    CHECK(oct[5].upper / oct[5].lower == Approx(std::pow(10.0, 0.3)).epsilon(1e-12));
    auto third = dsp::makeFractionalOctaveBands(3, 20.0, 20000.0);
    REQUIRE(third.size() == 31);
    CHECK(third.front().nominal == Approx(20.0));
    CHECK(third[1].nominal == Approx(25.0));
    CHECK(third[16].nominal == Approx(800.0));
    CHECK(dsp::frequencyLabel(12500.0) == "12.5k");
    // even fractions: 1 kHz is a band edge
    auto sixth = dsp::makeFractionalOctaveBands(6, 900.0, 1100.0);
    bool edgeAt1k = false;
    for (const auto& b : sixth) edgeAt1k |= std::abs(b.upper - 1000.0) < 1e-6;
    CHECK(edgeAt1k);
}

TEST_CASE("Band aggregation conserves power of white noise", "[octave]") {
    const double fs = 48000.0;
    const std::size_t n = 16384;
    const std::size_t bins = n / 2 + 1;
    std::vector<double> flat(bins, 1.0);  // unit power per bin
    auto bands = dsp::makeFractionalOctaveBands(3, 100.0, 10000.0);
    dsp::BandAggregator agg;
    agg.configureUniform(bands, fs / static_cast<double>(n), bins);
    std::vector<double> out(bands.size());
    agg.apply(flat, out);
    const double df = fs / static_cast<double>(n);
    for (std::size_t b = 0; b < bands.size(); ++b) {
        CHECK(out[b] == Approx((bands[b].upper - bands[b].lower) / df).epsilon(1e-9));
        CHECK_FALSE(agg.underResolved(b));
    }
}

TEST_CASE("Fractional-octave smoothing", "[smoothing]") {
    std::vector<double> f, v;
    for (int k = 1; k <= 2048; ++k) {
        f.push_back(k * 10.0);
        v.push_back(1.0);
    }
    v[1000] = 0.0;  // narrow notch
    dsp::FractionalOctaveSmoother sm;
    sm.configure(f, 3.0);
    std::vector<double> out(v.size());
    sm.apply(std::span<const double>(v), out);
    CHECK(out[10] == Approx(1.0));
    CHECK(out[1000] > 0.95);  // a single-bin notch is filled in by 1/3-octave smoothing
    CHECK(out[1000] < 1.0);
    sm.configure(f, 0.0);
    sm.apply(std::span<const double>(v), out);
    CHECK(out[1000] == 0.0);
}
